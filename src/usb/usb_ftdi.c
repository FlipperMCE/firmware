#include "usb_ftdi.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "bigmem.h"
#include "ini.h"
#include "sd.h"
#include "usb_device.h"

#include "pico/time.h"

#define STRING_MAX  31u

#define EP_IN       0x81
#define EP_OUT      0x02
#define PACKET      64u
/* Every packet to the computer starts with two status bytes. At most 511
 * bytes per transfer, so its last packet is short and ends the host's read. */
#define IN_MAX      511u
#define PAYLOAD_MAX (IN_MAX - 2u * ((IN_MAX + PACKET - 1u) / PACKET))
#define STATUS0     0x31u /* CTS, DSR */
#define STATUS1     0x60u /* transmitter empty */
/* Drivers set the port up when opening it (DTR, reset, purges, line
 * settings) and drop what arrived meanwhile; data waits this long after any
 * such request */
#define SETUP_HOLD_US 50000u

/* FTDI vendor requests that need an answer or tell something; the others
 * (reset and purge, baud rate, data format, flow control, event characters,
 * bit mode, EEPROM writes) have nothing to change here and are acknowledged. */
enum {
    REQ_RESET = 0x00, /* reset, purge RX, purge TX */
    REQ_MODEM_CTRL = 0x01,
    REQ_GET_MODEM_STATUS = 0x05,
    REQ_SET_LATENCY = 0x09,
    REQ_GET_LATENCY = 0x0a,
    REQ_READ_PINS = 0x0c,
    REQ_READ_EEPROM = 0x90,
};

/* ------------------------------------------------------------- the file */

static struct {
    bool valid;
    tusb_desc_device_t device;
    uint16_t ids[3]; /* vendor, product, release */
    char strings[3][STRING_MAX + 1]; /* manufacturer, product, serial */
} cfg;

static int parse(void *user, const char *section, const char *name, const char *value) {
    (void)user;
    /* The keys may stand in an [FTDI] section or at the top of the file */
    if (section[0] && strcasecmp(section, "FTDI") != 0)
        return 1;
    static const char *const ids[] = {"VID", "PID", "Release"};
    static const char *const strings[] = {"Manufacturer", "Product", "Serial"};
    for (unsigned i = 0; i < 3; ++i) {
        if (strcasecmp(name, ids[i]) == 0) {
            char *end;
            const unsigned long v = strtoul(value, &end, 0);
            if (*value && !*end && v <= 0xffffu)
                cfg.ids[i] = (uint16_t)v;
        } else if (strcasecmp(name, strings[i]) == 0) {
            strncpy(cfg.strings[i], value, STRING_MAX);
        }
    }
    return 1;
}

bool usb_ftdi_load(void) {
    memset(&cfg, 0, sizeof(cfg));
    const int fd = sd_open(USB_FTDI_CONFIG_PATH, O_RDONLY);
    if (fd < 0)
        return false;
    cfg.ids[2] = 0x0600;
    ini_parse_sd_file(fd, parse, NULL);
    sd_close(fd);

    tusb_desc_device_t *d = &cfg.device;
    d->bLength = sizeof(*d);
    d->bDescriptorType = TUSB_DESC_DEVICE;
    d->bcdUSB = 0x0200;
    d->bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE;
    d->idVendor = cfg.ids[0];
    d->idProduct = cfg.ids[1];
    d->bcdDevice = cfg.ids[2];
    d->iManufacturer = cfg.strings[0][0] ? 1 : 0;
    d->iProduct = cfg.strings[1][0] ? 2 : 0;
    d->iSerialNumber = cfg.strings[2][0] ? 3 : 0;
    d->bNumConfigurations = 1;
    cfg.valid = d->idVendor && d->idProduct;
    return cfg.valid;
}

bool usb_ftdi_available(void) {
    return cfg.valid;
}

/* ------------------------------------------------------------ descriptors */

static const uint8_t config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, TUD_CONFIG_DESC_LEN + 9 + 7 + 7, 0, 100),
    9, TUSB_DESC_INTERFACE, 0, 0, 2, TUSB_CLASS_VENDOR_SPECIFIC, 0xff, 0xff, 0,
    7, TUSB_DESC_ENDPOINT, EP_IN, TUSB_XFER_BULK, U16_TO_U8S_LE(PACKET), 0,
    7, TUSB_DESC_ENDPOINT, EP_OUT, TUSB_XFER_BULK, U16_TO_U8S_LE(PACKET), 0,
};

static const uint8_t *usb_ftdi_device_descriptor(void) {
    return (const uint8_t *)&cfg.device;
}

static const uint8_t *usb_ftdi_config_descriptor(void) {
    return config_desc;
}

static const char *usb_ftdi_string(uint8_t index) {
    return index >= 1 && index <= 3 && cfg.strings[index - 1][0] ? cfg.strings[index - 1] : NULL;
}

/* ------------------------------------------------------------- the driver */

#define in_buf  bigmem.usbgecko.ftdi_in
#define out_buf bigmem.usbgecko.ftdi_out

static struct {
    uint8_t ep_in, ep_out; /* 0 while not configured */
    bool in_busy, out_busy;
    bool status_due;        /* last transfer ended with a full packet */
    bool dtr_known, dtr;    /* the host drives DTR (a tty: set while open) */
    bool opened;            /* reset or purge since DTR last went low (D2XX) */
    uint64_t hold_until_us; /* no data before: the host is setting up */
    uint8_t latency_ms;
    uint16_t in_len, in_payload;
    uint16_t out_len, out_pos;
    uint64_t in_done_us;    /* the computer last took a transfer */
} st;

static void usb_ftdi_drv_init(void) {
    memset(&st, 0, sizeof(st));
    st.latency_ms = 16;
}

static void usb_ftdi_drv_reset(uint8_t rhport) {
    (void)rhport;
    usb_ftdi_drv_init();
}

/* One packet at a time, like the chip: a longer transfer ends only on a short
 * packet, and a host write that is a multiple of 64 bytes sends none, so its
 * tail would wait in the buffer until the next write. */
static void arm_out(void) {
    st.out_len = st.out_pos = 0;
    st.out_busy = st.ep_out && usbd_edpt_xfer(0, st.ep_out, out_buf, PACKET);
}

void usb_ftdi_restart_transfer(uint8_t ep) {
    /* The aborted transfer has no completion callback. Leave unread OUT
     * data intact and let the next flush submit fresh IN data. */
    if (ep == st.ep_out && st.out_busy)
        arm_out();
    else if (ep == st.ep_in)
        st.in_busy = false;
}

static void start_in(uint16_t len) {
    st.in_busy = usbd_edpt_xfer(0, st.ep_in, in_buf, len);
}

static uint16_t usb_ftdi_drv_open(uint8_t rhport, tusb_desc_interface_t const *itf, uint16_t max_length) {
    const uint16_t len = sizeof(tusb_desc_interface_t) + 2 * sizeof(tusb_desc_endpoint_t);
    if (itf->bInterfaceClass != TUSB_CLASS_VENDOR_SPECIFIC || itf->bInterfaceSubClass != 0xff
        || itf->bInterfaceProtocol != 0xff || itf->bNumEndpoints != 2 || max_length < len)
        return 0;
    if (!usbd_open_edpt_pair(rhport, tu_desc_next(itf), 2, TUSB_XFER_BULK, &st.ep_out, &st.ep_in))
        return 0;
    arm_out();
    return len;
}

static bool usb_ftdi_drv_xfer(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) {
    (void)rhport;
    (void)result;
    if (ep_addr == st.ep_in) {
        st.in_busy = false;
        st.in_done_us = time_us_64();
        return true;
    }
    if (ep_addr == st.ep_out) {
        st.out_busy = false;
        st.out_len = (uint16_t)xferred_bytes;
        st.out_pos = 0;
        if (!st.out_len)
            arm_out();
        return true;
    }
    return false;
}

static bool usb_ftdi_control(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request) {
    if (request->bmRequestType_bit.type != TUSB_REQ_TYPE_VENDOR)
        return false;
    if (stage != CONTROL_STAGE_SETUP)
        return true;

    if (request->bmRequestType_bit.direction == TUSB_DIR_OUT) {
        if (request->bRequest == REQ_SET_LATENCY)
            st.latency_ms = (uint8_t)request->wValue ? (uint8_t)request->wValue : 1;
        st.hold_until_us = time_us_64() + SETUP_HOLD_US;
        if (request->bRequest == REQ_RESET)
            st.opened = true;
        if (request->bRequest == REQ_MODEM_CTRL && (request->wValue & 0x0100)) {
            st.dtr_known = true;
            st.dtr = request->wValue & 1;
            if (!st.dtr)
                st.opened = false;
        }
        return tud_control_status(rhport, request);
    }

    static uint8_t reply[2];
    uint16_t len = 1;
    switch (request->bRequest) {
        case REQ_GET_MODEM_STATUS:
            reply[0] = STATUS0;
            reply[1] = STATUS1;
            len = 2;
            break;
        case REQ_GET_LATENCY:
            reply[0] = st.latency_ms;
            break;
        case REQ_READ_PINS:
            reply[0] = 0;
            break;
        case REQ_READ_EEPROM: /* erased */
            reply[0] = reply[1] = 0xff;
            len = 2;
            break;
        default:
            return false;
    }
    if (len > request->wLength)
        len = request->wLength;
    return tud_control_xfer(rhport, request, reply, len);
}

/* ------------------------------------------------------------ byte stream */

/* A tty driver (macOS, Linux) keeps reading while the port is closed, but
 * sets DTR only while it is open. Without DTR, as with D2XX: someone reads.
 * The Windows driver drops DTR when the device is plugged in and D2XX never
 * raises it, so DTR low counts as closed only until a program resets or
 * purges the device, as D2XX programs do after opening it. */
static bool usb_ftdi_connected(void) {
    if (!st.ep_in)
        return false;
    if (st.dtr_known && st.dtr)
        return true;
    if (st.dtr_known && !st.opened)
        return false;
    const uint64_t window = (2u * st.latency_ms + 100u) * 1000u;
    return st.ep_in && st.in_done_us && time_us_64() - st.in_done_us < window;
}

static uint32_t usb_ftdi_write_available(void) {
    if (!st.ep_in || st.in_busy || time_us_64() < st.hold_until_us)
        return 0;
    return PAYLOAD_MAX - st.in_payload;
}

static uint32_t usb_ftdi_write(const uint8_t *data, uint32_t len) {
    uint32_t n = 0;
    while (n < len && usb_ftdi_write_available()) {
        if (st.in_len % PACKET == 0) {
            in_buf[st.in_len++] = STATUS0;
            in_buf[st.in_len++] = STATUS1;
        }
        in_buf[st.in_len++] = data[n++];
        ++st.in_payload;
    }
    return n;
}

/* Sends what was written; without data a status packet now and then, as the
 * chip does after its latency time, which also tells that someone reads. */
static void usb_ftdi_flush(void) {
    if (!st.ep_in || st.in_busy)
        return;
    if (st.in_len) {
        st.status_due = st.in_len % PACKET == 0;
        start_in(st.in_len);
        st.in_len = st.in_payload = 0;
    } else if (st.status_due || time_us_64() - st.in_done_us >= st.latency_ms * 1000u) {
        in_buf[0] = STATUS0;
        in_buf[1] = STATUS1;
        st.status_due = false;
        start_in(2);
    }
}

static uint32_t usb_ftdi_read_available(void) {
    return st.out_busy ? 0 : (uint32_t)(st.out_len - st.out_pos);
}

static uint32_t usb_ftdi_read(uint8_t *data, uint32_t max) {
    uint32_t n = usb_ftdi_read_available();
    if (!n)
        return 0;
    if (n > max)
        n = max;
    memcpy(data, &out_buf[st.out_pos], n);
    st.out_pos = (uint16_t)(st.out_pos + n);
    if (st.out_pos >= st.out_len)
        arm_out();
    return n;
}

const usb_gecko_port_t usb_ftdi_port = {
    usb_ftdi_connected, usb_ftdi_write_available, usb_ftdi_write,
    usb_ftdi_flush, usb_ftdi_read_available, usb_ftdi_read,
};

/* ----------------------------------------------------------- the device */

static const usbd_class_driver_t driver = {
    .name = "FTDI",
    .init = usb_ftdi_drv_init,
    .reset = usb_ftdi_drv_reset,
    .open = usb_ftdi_drv_open,
    .control_xfer_cb = usb_ftdi_control,
    .xfer_cb = usb_ftdi_drv_xfer,
    .sof = NULL,
};

const usb_device_t usb_ftdi_device = {
    .device = usb_ftdi_device_descriptor,
    .config = usb_ftdi_config_descriptor,
    .string = usb_ftdi_string,
    .driver = &driver,
    /* TinyUSB hands requests to the device here; FTDI drivers send theirs so */
    .vendor_control = usb_ftdi_control,
};
