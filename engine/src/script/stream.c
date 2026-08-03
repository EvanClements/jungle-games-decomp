#include "jungle/stream.h"

static uint16_t rd16(const uint8_t *b, size_t p) {
    return (uint16_t)(b[p] | (uint16_t)(b[p + 1] << 8));
}

/* Fixed per-tag sizes from the engine's RecordSize table (0xD478).
   Returns 0 for tags not in the table. */
static uint16_t fixed_size(uint16_t tag) {
    switch (tag) {
    case 0x00: return 4;
    case 0x02: case 0x03: case 0x09: case 0x0A: case 0x0B: case 0x0E:
    case 0x15: case 0x1D: case 0x1F: case 0x23: case 0x25: case 0x35:
    case 0x40: case 0x43: case 0x51: case 0x5D: case 0x60: case 0x6A:
        return 4;
    case 0x04: case 0x12: case 0x16: case 0x17: case 0x21: return 18;
    case 0x05: case 0x0F: case 0x1E: case 0x24: case 0x27: case 0x28:
    case 0x29: case 0x2E: case 0x34: case 0x39: case 0x3A: case 0x3F:
    case 0x55:
        return 8;
    case 0x06: case 0x11: case 0x5C: return 14;
    case 0x07: case 0x22: case 0x2A: case 0x30: case 0x3B: case 0x3C:
    case 0x46: case 0x50: case 0x53: case 0x58:
        return 10;
    case 0x08: return 28;
    case 0x0C: case 0x13: case 0x18: case 0x31: case 0x36: case 0x37:
    case 0x4B: case 0x61:
        return 12;
    case 0x0D: case 0x2C: case 0x2D: case 0x45: return 2;
    case 0x10: return 24;
    case 0x14: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x20:
    case 0x2F: case 0x41: case 0x42: case 0x44: case 0x47: case 0x48:
    case 0x49: case 0x54: case 0x57: case 0x5E: case 0x71:
        return 6;
    case 0x32: return 20;
    case 0x38: return 32;
    case 0x3D: case 0x52: case 0x56: case 0x77: return 16;
    case 0x3E: return 22;
    default: return 0;
    }
}

uint16_t jg_record_size_raw(const uint8_t *buf, size_t len, size_t pos) {
    if (pos + 2 > len) return 0;
    uint16_t tag = rd16(buf, pos);
    switch (tag) {
    case 0x01: return pos + 6 > len ? 0 : (uint16_t)((buf[pos + 5] + 3) * 2);
    case 0x4C: return pos + 4 > len ? 0 : rd16(buf, pos + 2);
    case 0x4D: return pos + 6 > len ? 0 : rd16(buf, pos + 4);
    case 0x4E: return pos + 8 > len ? 0 : rd16(buf, pos + 6);
    case 0x4F: return pos + 6 > len ? 0 : rd16(buf, pos + 4);
    case 0x59: return pos + 4 > len ? 0 : rd16(buf, pos + 2);
    case 0x26: return pos + 4 > len ? 0 : rd16(buf, pos + 2);
    case 0x2B: return pos + 8 > len ? 0 : rd16(buf, pos + 6);
    default:   return fixed_size(tag);
    }
}

jg_status jg_record_size(const uint8_t *buf, size_t len, size_t pos,
                         uint16_t *tag, uint16_t *size, jg_error *e) {
    if (pos + 2 > len) {
        jg_error_set(e, "record_size: pos %zu out of bounds (len %zu)", pos, len);
        return JG_ERR;
    }
    uint16_t t = rd16(buf, pos);
    uint16_t sz = jg_record_size_raw(buf, len, pos);
    if (sz < 2 || pos + sz > len) {
        jg_error_set(e, "record_size: tag %#x unframeable at %zu", t, pos);
        return JG_ERR;
    }
    if (tag)  *tag = t;
    if (size) *size = sz;
    return JG_OK;
}
