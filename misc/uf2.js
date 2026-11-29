
// UF2:
const UF2_MAGIC_START0 = 0x0A324655;
const UF2_MAGIC_START1 = 0x9E5D5157;
const UF2_MAGIC_END = 0x0AB16F30;
const UF2_BLOCK_SIZE = 512;
const UF2_PAYLOAD_SIZE = 256;
const UF2_FAMILY_ID = 0xe48bff56;
const UF2_BASE_ADDR = 0x101fb000;
const UF2_FAMILY_ID_PRESENT = 0x00002000;
const FLASH_BASE_ADDR = 0x10000000;
const FLASH_APP_END = 0x10100000;
const SPLASH_IMAGE_SIZE = 1032;

function validateFirmwareUf2(buffer) {
    if (buffer.byteLength === 0 || buffer.byteLength % UF2_BLOCK_SIZE !== 0) {
        throw new Error("Expected a non-empty UF2 file with 512-byte blocks.");
    }
    const view = new DataView(buffer);
    const blockCount = buffer.byteLength / UF2_BLOCK_SIZE;
    const addresses = new Set();
    const blockNumbers = new Set();

    for (let i = 0; i < blockCount; ++i) {
        const ptr = i * UF2_BLOCK_SIZE;
        const word = (offset) => view.getUint32(ptr + offset, true);
        if (word(0) !== UF2_MAGIC_START0 || word(4) !== UF2_MAGIC_START1 ||
            word(508) !== UF2_MAGIC_END) {
            throw new Error(`Invalid UF2 magic in block ${i}.`);
        }
        if (word(8) !== UF2_FAMILY_ID_PRESENT || word(28) !== UF2_FAMILY_ID) {
            throw new Error(`Block ${i} must be an RP2040 flash block.`);
        }
        const address = word(12);
        if (word(16) !== UF2_PAYLOAD_SIZE || address % UF2_PAYLOAD_SIZE !== 0 ||
            address < FLASH_BASE_ADDR || address + UF2_PAYLOAD_SIZE > FLASH_APP_END) {
            throw new Error(`Block ${i} is outside the FlipperMCE application layout.`);
        }
        const blockNumber = word(20);
        if (addresses.has(address) || blockNumbers.has(blockNumber) ||
            blockNumber >= blockCount || word(24) !== blockCount) {
            throw new Error(`Duplicate or inconsistent UF2 block ${i}.`);
        }
        addresses.add(address);
        blockNumbers.add(blockNumber);
    }
    if (!addresses.has(FLASH_BASE_ADDR)) {
        throw new Error("Firmware UF2 is missing the first flash page.");
    }
}


function payloadToUf2(arrayBuffer) {
    const origData = new Uint8Array(arrayBuffer);
    if (origData.length !== SPLASH_IMAGE_SIZE) {
        throw new Error(`A FlipperMCE splash must be ${SPLASH_IMAGE_SIZE} bytes.`);
    }

    // The zero-initialized byte after the splash is the flash marker.
    const data = new Uint8Array(SPLASH_IMAGE_SIZE + 1);
    data.set(origData);

    const numBlocks = Math.ceil(data.length / UF2_PAYLOAD_SIZE);
    const uf2 = new Uint8Array(numBlocks * UF2_BLOCK_SIZE);

    for (let blockNum = 0; blockNum < numBlocks; ++blockNum) {
        const ptr = blockNum * UF2_BLOCK_SIZE;
        const payload = data.subarray(blockNum * UF2_PAYLOAD_SIZE, (blockNum + 1) * UF2_PAYLOAD_SIZE);

        const view = new DataView(uf2.buffer, ptr, UF2_BLOCK_SIZE);
        view.setUint32(0, UF2_MAGIC_START0, true);
        view.setUint32(4, UF2_MAGIC_START1, true);
        view.setUint32(8, UF2_FAMILY_ID_PRESENT, true);
        view.setUint32(12, UF2_BASE_ADDR + blockNum * UF2_PAYLOAD_SIZE, true);
        view.setUint32(16, UF2_PAYLOAD_SIZE, true);
        view.setUint32(20, blockNum, true);
        view.setUint32(24, numBlocks, true);
        view.setUint32(28, UF2_FAMILY_ID, true);
        uf2.set(payload, ptr + 32);
        view.setUint32(UF2_BLOCK_SIZE - 4, UF2_MAGIC_END, true);
    }
    return uf2;
}

function combineFirmwareAndSplash(firmware, splashPayload) {
    validateFirmwareUf2(firmware);
    const splash = payloadToUf2(splashPayload);
    const totalSize = firmware.byteLength + splash.byteLength;
    const mergedUf2 = new Uint8Array(totalSize);
    mergedUf2.set(new Uint8Array(firmware), 0);
    mergedUf2.set(splash, firmware.byteLength);

    const numBlocks = Math.ceil(mergedUf2.length / UF2_BLOCK_SIZE);

    for (let blockNum = 0; blockNum < numBlocks; ++blockNum) {
        const ptr = blockNum * UF2_BLOCK_SIZE;

        const view = new DataView(mergedUf2.buffer, ptr, UF2_BLOCK_SIZE);
        view.setUint32(20, blockNum, true);
        view.setUint32(24, numBlocks, true);
    }

    return mergedUf2;
}
