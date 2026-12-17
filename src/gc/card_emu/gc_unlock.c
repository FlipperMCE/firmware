// Includes
#include "gc_unlock.h"
#include <debug.h>
#include <stdint.h>
#include <string.h>
#include "card_emu/gc_mc_data_interface.h"
#include "gc_memory_card.h"
#include "gc_mc_internal.h"
#include "util.h"
#include "hardware/dma.h"

#if LOG_LEVEL_GC_UL == 0
#define log(x...)
#else
#define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_GC_UL, level, fmt, ##x)
#endif

/*
 * The card's unlock scrambler, ported from the reference memory card cipher:
 * extract_flash_id() derives the flash ID from the card serial, exnor()/
 * exnor_1st() and bitrev() are the cipher primitives, and init_cipher()/
 * update_cipher() seed and advance the keystream that encrypts message 2.
 */

int unlock_stage = 0;
static uint32_t card_cipher;

static uint32_t initial_offset_u32 = 0x0;
static uint32_t initial_length_u32 = 0x0;


static void __time_critical_func(extract_flash_id)(uint8_t *flash_id, uint8_t *serial, uint64_t seed)
{
    /* Derive the 12 byte flash ID from the card serial. Each byte advances an
     * LCG (the SDK's rand: a = 0x41c64e6d, c = 0x3039), subtracts it from the
     * serial, then advances the LCG again and clamps the state to 15 bits. */
    uint64_t rand = seed;

    for (int i = 0; i < 12; i++) {
        rand = ((rand * 0x41c64e6dULL) + 0x3039ULL) >> 16;
        flash_id[i] = serial[i] - ((uint8_t)rand & 0xff);
        rand = ((rand * 0x41c64e6dULL) + 0x3039ULL) >> 16;
        rand &= 0x7fffULL;
    }
}

static uint32_t __time_critical_func(exnor_1st)(uint32_t a,uint32_t b)
{
	uint32_t d,e,f,r1,r2,r3,r4;

    for (uint32_t c = 0; c < b; c++) {
		d = (a>>23);
		e = (a>>15);
		f = (a>>7);
		r1 = (a^f);
		r2 = (e^r1);
		r3 = ~(d^r2);		//eqv(d,r2)
		e = (a>>1);
		r4 = ((r3<<30)&0x40000000);
		a = (e|r4);
	};
	return a;
}


static uint32_t __time_critical_func(exnor)(uint32_t a,uint32_t b)
{
	uint32_t d,e,f,r1,r2,r3,r4;

    for (uint32_t c = 0; c < b; c++) {
		d = (a<<23);
		e = (a<<15);
		f = (a<<7);
		r1 = (a^f);
		r2 = (e^r1);
		r3 = ~(d^r2);		//eqv(d,r2)
		e = (a<<1);
		r4 = ((r3>>30)&0x02);
		a = (e|r4);
	};
	return a;
}



static uint32_t __time_critical_func(bitrev)(uint32_t val)
{
	uint32_t cnt,val1,ret,shift,shift1;

	cnt = 0;
	ret = 0;
	shift = 1;
	shift1 = 0;
	while(cnt<32) {
		if(cnt<=15) {
			val1 = val&(1<<cnt);
			val1 <<= ((31-cnt)-shift1);
			ret |= val1;
			shift1++;
		} else if(cnt==31) {
			val1 = val>>31;
			ret |= val1;
		} else {
			val1 = 1;
			val1 = val&(1<<cnt);
			val1 >>= shift;
			ret |= val1;
			shift += 2;
		}
		cnt++;
	}
	return ret;
}

/* Seed the keystream from message 1's address and length */
static void __time_critical_func(init_cipher)(uint32_t* cipher, uint32_t offset, uint32_t count) {
    uint32_t val = exnor_1st(offset,(count<<3)+1);
    {
        uint32_t a,b,c,r1,r2,r3;
        a = (val>>23);
        b = (val>>15);
        c = (val>>7);
        r1 = (val^c);
        r2 = (b^r1);
        r3 = ~(a^r2);
        r1 = (val|(r3<<31));
        *cipher = bitrev(r1);
    }
}

/* Advance the keystream by `count` bits (one 32 bit word between replies) */
static void __time_critical_func(update_cipher)(uint32_t* cipher, uint32_t count) {
    uint32_t val = exnor(*cipher,count);
    {
        uint32_t a,b,c,r1,r2,r3;
        a = (val<<23);
        b = (val<<15);
        c = (val<<7);
        r1 = (val^c);
        r2 = (b^r1);
        r3 = ~(a^r2);
        r1 = (val|(r3>>31));
        *cipher = r1;
    }
}

/*
 * Unlock (__dounlock in the CARD library): four reads (0x52) of the locked
 * card, each the command, four address bytes, the latency filler and then the
 * bytes the host reads.
 *
 * 1. Address 0x7FEC8000..0x7FECF000, 4..32 bytes read. Address and length
 *    seed the card's cipher; what the card returns does not matter.
 * 2. Address 0, length + 20 bytes read. The first 20 bytes: the flash ID (12
 *    bytes, derived from the serial in the card header) and an 8 byte
 *    challenge, encrypted with the cipher. The host keeps the flash ID (SRAM,
 *    later checked against the card header) and sends the challenge to its DSP.
 * 3, 4. Addresses derived from the DSP's answer. A real card checks them; the
 *    host checks nothing it reads back, only that the card is unlocked after.
 *
 * Message 1 is recognised by its address, so an unlock the host starts over
 * always starts over here too. The reads that follow it are messages 2 to 4;
 * any other memory card command in between ends the unlock (mc_main_loop);
 * the ID probe and MMCE requests do not.
 * The message 2 reply must be ready within the latency filler (64 us at
 * 16 MHz): the flash ID is therefore worked out during message 1.
 */

static uint8_t card_flash_id[12] __attribute__((aligned(4)));
static bool    flash_id_unlocked_successfully = false;

bool __time_critical_func(mc_unlock_update_flash_id)(void) {
    uint8_t new_flash_id[12] = { 0 };
    bool changed = !flash_id_unlocked_successfully;
    gc_mc_data_interface_setup_read_page(0, false);
    volatile gc_mcdi_page_t *page = gc_mc_data_interface_get_page();
    gc_mc_data_interface_wait_for_byte(20);
    extract_flash_id(new_flash_id, (uint8_t *)page->data, swap64(*(uint64_t *)&page->data[12]));
    changed = (memcmp(new_flash_id, card_flash_id, sizeof(card_flash_id)) != 0) || changed;
    flash_id_unlocked_successfully = !changed;
    memcpy(card_flash_id, new_flash_id, sizeof(card_flash_id));
    return changed;
}


/* Message 1, called with the latency DMA running */
void __time_critical_func(mc_unlock_stage_0)(uint32_t address) {
    uint8_t _;
    initial_offset_u32 = address;
    initial_length_u32 = 0U;
    unlock_stage = 0;

    (void)mc_unlock_update_flash_id();

    if (!gc_mc_wait_dma(DMA_WAIT_CHAN) || reset)
        return;
    while (gc_receive(&_) != RECEIVE_RESET)
        initial_length_u32++;

    unlock_stage = 1;
}

/* Message 2: flash ID and challenge, encrypted */
static void __time_critical_func(unlock_send_flash_id)(void) {
    uint8_t _;
    /* The challenge is zeros: the card does not check the console */
    uint32_t reply[5] = {
        swap32(((uint32_t *)card_flash_id)[0]),
        swap32(((uint32_t *)card_flash_id)[1]),
        swap32(((uint32_t *)card_flash_id)[2]),
        0,
        0,
    };
    init_cipher(&card_cipher, initial_offset_u32, initial_length_u32);
    for (int i = 0; i < 5; i++) {
        if (i > 0)
            update_cipher(&card_cipher, 32);
        reply[i] ^= card_cipher;
    }

    if (!gc_mc_wait_dma(DMA_WAIT_CHAN) || reset)
        return;

    for (int i = 0; i < 5; i++) {
        gc_mc_respond((uint8_t)(reply[i] >> 24));
        gc_mc_respond((uint8_t)(reply[i] >> 16));
        gc_mc_respond((uint8_t)(reply[i] >> 8));
        gc_mc_respond((uint8_t)reply[i]);
        for (int j = 0; j < 4; j++)
            gc_receiveOrNextCmd(&_);
    }
}

/* Messages 2 to 4, called with the latency DMA running */
void __time_critical_func(mc_unlock)(void) {
    switch (unlock_stage) {
        case 1:
            unlock_send_flash_id();
            unlock_stage = 2;
            break;
        case 2:
            unlock_stage = 3;
            break;
        default:
            card_state |= CARD_UNLOCKED | CARD_READY;
            unlock_stage = 0;
            flash_id_unlocked_successfully = true;
            log(LOG_TRACE, "Unlocked\n");
            break;
    }
}
