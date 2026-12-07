/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Persistent storage on the SPI NOR.
 *
 * Every object has an A/B sector pair. A save goes to the copy that is not
 * the current one: erase the sector, program the payload (from offset 256),
 * then the 32-byte header at offset 0 last. The header is the commit record;
 * on load the valid copy with the highest seq wins, so a torn write leaves
 * the previous copy in charge.
 *
 * Flash access goes through three hooks (also used by the host test):
 *   st_read(off, dst, n)   st_erase(off)   st_prog(off, src, n)
 */
#include "../hal/fm1_flash_map.h"
#define ST_MAGIC 0x554C4546u                   /* "FELU" */
#define ST_SECTOR 4096u
#define ST_PAYLOAD_OFF 256u
#define ST_PAYLOAD_MAX (ST_SECTOR - ST_PAYLOAD_OFF)

/* flash map (FL_DATA 0x97000..0xDFFFF, FL_GLOB 0xFC000..): settings 0xFC000, projects 0x97000..0x9EFFF,
 * user sample slots 0xA0000..0xDBFFF (eng_sample.c), user preset banks 0xDC000..0xDFFFF (upreset.c),
 * Jangada: the working project (autosave, project.c): copy A 0x9F000, copy B 0xFE000 (the two sectors
 * left free, as SLOOP uses them); the FM6 patch bank 1 (fm6_bank.c, FL_FM6 0xE5000..0xE8FFF): B1..B16
 * 0xE5000 / 0xE6000, B17..B32 0xE7000 / 0xE8000 (after the update staging 0xE0000..0xE4FFF, before the
 * official firmware's BTIF sector 0xE9000); the FM6 patch bank 2 (FL_FM6B 0x93000..0x96FFF, the four sectors
 * between the app area and FL_DATA): B33..B48 0x93000 / 0x94000, B49..B64 0x95000 / 0x96000. The app is linked
 * into [0x4120, 0x920DC) (app.ld) and its package region ends below 0x93000 (fm1pkg_make.py: a fixed app slot);
 * the update loader writes only [0x4000, 0x93000) and above it erases only a sector whose last 256 bytes hold an
 * update record (ldr_core.c ldr_records_drop: a bank half ends 2320 bytes into its sector, the tail stays
 * erased). Not used: 0xE9000..0xFBFFF (BTIF, USR) */
enum { OBJ_SETTINGS, OBJ_PROJECT0, OBJ_UPRESET0 = OBJ_PROJECT0 + 4, OBJ_AUTOSAVE = OBJ_UPRESET0 + 2, OBJ_FM6BANK0,
       OBJ_FM6BANK2 = OBJ_FM6BANK0 + 2, OBJ_COUNT = OBJ_FM6BANK2 + 2 };   /* (Jangada 0.6: bank 2 appended) */

typedef struct {
    uint32_t magic;
    uint16_t type, slot;
    uint32_t seq, len, crc, rsv[2];
    uint32_t hcrc;
} st_hdr_t;

static int st_read(uint32_t off, void *dst, uint32_t n);
static int st_erase(uint32_t off);
static int st_prog(uint32_t off, const void *src, uint32_t n);

static uint32_t st_crc32(const void *p, uint32_t n)   /* zlib CRC-32, 4 bits per step */
{
    static const uint32_t T[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu};
    const uint8_t *b = p;
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *b++;
        c = (c >> 4) ^ T[c & 15u];
        c = (c >> 4) ^ T[c & 15u];
    }
    return ~c;
}

#if BOARD_SMK37
/* SMK-37 Pro store:
 *   9 A/B pairs in [0x9D000, 0xAF000), owner tag at 0xAF000:
 *     0..3  0x9D000..0xA4FFF  OBJ_PROJECT0..3
 *     4..5  0xA5000..0xA8FFF  OBJ_UPRESET0..1
 *     6     0xA9000..0xAAFFF  OBJ_AUTOSAVE
 *     7     0xAB000..0xACFFF  OBJ_FM6BANK0 (first half of FM6 bank 1)
 *     8     0xAD000..0xAEFFF  OBJ_SETTINGS
 *           0xAF000           ST_OWNER_TAG ("SMK37DATAJANGADA", 16 B)
 *   3 A/B pairs in [0xB1000, 0xB7000):
 *     0     0xB1000..0xB2FFF  OBJ_FM6BANK0 + 1 (second half of FM6 bank 1)
 *     1..2  0xB3000..0xB6FFF  OBJ_FM6BANK2 + 0..1 (FM6 bank 2) */
#define ST_SMK_BASE   0x0009D000u
#define ST_SMK_AUTO   (ST_SMK_BASE + 6u * 2u * ST_SECTOR)   /* 0xA9000 */
#define ST_SMK_FM60   (ST_SMK_BASE + 7u * 2u * ST_SECTOR)   /* 0xAB000 */
#define ST_SMK_SETT   (ST_SMK_BASE + 8u * 2u * ST_SECTOR)   /* 0xAD000 */
#define ST_OWNER_OFF  0x000AF000u
#define ST_SMK_EXT    0x000B1000u
_Static_assert(ST_SMK_SETT + 2u * ST_SECTOR == ST_OWNER_OFF, "SMK-37 store fits below owner tag");
_Static_assert(ST_OWNER_OFF + 2u * ST_SECTOR == ST_SMK_EXT, "SMK-37 owner tag below ext store");
_Static_assert(ST_SMK_EXT + 3u * 2u * ST_SECTOR <= 0xBB000u, "SMK-37 ext store fits below OTA area");

static uint32_t st_sector(uint32_t obj, uint32_t copy)  /* flash offset of copy A (0) / B (1) */
{
    if (obj == OBJ_SETTINGS)
        return ST_SMK_SETT + copy * ST_SECTOR;
    if (obj == OBJ_AUTOSAVE)
        return ST_SMK_AUTO + copy * ST_SECTOR;
    if (obj == OBJ_FM6BANK0)
        return ST_SMK_FM60 + copy * ST_SECTOR;
    if (obj >= OBJ_FM6BANK0 + 1u)
        return ST_SMK_EXT + (obj - (OBJ_FM6BANK0 + 1u)) * 2u * ST_SECTOR + copy * ST_SECTOR;
    if (obj >= OBJ_UPRESET0)
        return ST_SMK_BASE + (4u + obj - OBJ_UPRESET0) * 2u * ST_SECTOR + copy * ST_SECTOR;
    return ST_SMK_BASE + (obj - OBJ_PROJECT0) * 2u * ST_SECTOR + copy * ST_SECTOR;
}
#else
static uint32_t st_sector(uint32_t obj, uint32_t copy)  /* flash offset of copy A (0) / B (1) */
{
    if (obj == OBJ_SETTINGS)
        return 0xFC000u + copy * ST_SECTOR;
    if (obj == OBJ_AUTOSAVE)
        return copy ? 0xFE000u : 0x9F000u;
    if (obj >= OBJ_FM6BANK2)                         /* Jangada: FM6 bank 2, below FL_DATA */
        return 0x93000u + (obj - OBJ_FM6BANK2) * 2u * ST_SECTOR + copy * ST_SECTOR;
    if (obj >= OBJ_FM6BANK0)
        return 0xE5000u + (obj - OBJ_FM6BANK0) * 2u * ST_SECTOR + copy * ST_SECTOR;
    if (obj >= OBJ_UPRESET0)
        return 0xDC000u + (obj - OBJ_UPRESET0) * 2u * ST_SECTOR + copy * ST_SECTOR;
    return 0x97000u + (obj - OBJ_PROJECT0) * 2u * ST_SECTOR + copy * ST_SECTOR;
}
#endif

static uint8_t st_buf[ST_PAYLOAD_MAX] __attribute__((aligned(4)));
/* Jangada: what st_buf holds, CRC-checked (st_body; ~0 = nothing, also while st_save fills it): st_view of
 * that object is served from it without another read of the flash (fm6_bank.c reads one record at a time:
 * 32 of them for a bank dump or export were 32 reads of the whole half) */
static uint32_t st_buf_obj = ~0u, st_buf_len;

static int st_head(uint32_t obj, uint32_t copy, st_hdr_t *h)   /* commit record valid: 0 */
{
    if (obj >= OBJ_COUNT || copy > 1u)
        return -1;
    if (st_read(st_sector(obj, copy), h, sizeof *h))
        return -1;
    if (h->magic != ST_MAGIC || h->type != obj || h->slot != copy || h->len > ST_PAYLOAD_MAX ||   /* (slot: the
                                                     * copy it was written to; after SLOOP 2.3 / Felucca 1.0) */
        h->hcrc != st_crc32(h, sizeof *h - 4u))
        return -1;
    return 0;
}

static int st_body(uint32_t obj, uint32_t copy, const st_hdr_t *h)   /* payload -> st_buf, CRC ok: 0 */
{
    st_buf_obj = ~0u;
    if (st_read(st_sector(obj, copy) + ST_PAYLOAD_OFF, st_buf, h->len) || st_crc32(st_buf, h->len) != h->crc)
        return -1;
    st_buf_obj = obj;
    st_buf_len = h->len;
    return 0;
}

/* the current copy: the valid one with the highest seq (A on a tie), -1 when
 * neither is valid. Headers first, so only the winner's payload is read (it
 * is left in st_buf); *h gets its header. */
static int st_current(uint32_t obj, st_hdr_t *h)
{
    st_hdr_t a, b;
    int va = st_head(obj, 0, &a) == 0, vb = st_head(obj, 1, &b) == 0;
    if (vb && (!va || b.seq > a.seq)) {
        if (st_body(obj, 1, &b) == 0) {
            *h = b;
            return 1;
        }
        vb = 0;
    }
    if (va && st_body(obj, 0, &a) == 0) {
        *h = a;
        return 0;
    }
    if (vb && st_body(obj, 1, &b) == 0) {
        *h = b;
        return 1;
    }
    return -1;
}

/* load object into dst (up to max bytes); returns the length, or -1 */
static int st_load(uint32_t obj, void *dst, uint32_t max)
{
    uint32_t i;
    st_hdr_t h;
    if (st_current(obj, &h) < 0)
        return -1;
    if (h.len > max)
        h.len = max;
    for (i = 0; i < h.len; i++)
        ((uint8_t *)dst)[i] = st_buf[i];
    return (int)h.len;
}

/* Jangada: the current copy's payload in place (st_buf), *len its length; valid until the next storage
 * call. 0 = none (fm6_bank.c reads one record of a bank without a buffer of its own). The object st_buf
 * already holds (st_buf_obj: the last body read or written, every write of it goes through here) is
 * served without a read */
static const uint8_t *st_view(uint32_t obj, uint32_t *len)
{
    st_hdr_t h;
    if (st_buf_obj != obj && st_current(obj, &h) < 0)
        return 0;
    *len = st_buf_len;
    return st_buf;
}

static int st_save(uint32_t obj, const void *src, uint32_t len)
{
    uint32_t seq, base, off;
    int cur, rc;
    st_hdr_t h;
    if (obj >= OBJ_COUNT || len > ST_PAYLOAD_MAX)
        return -1;
    cur = st_current(obj, &h);
    seq = cur < 0 ? 0u : h.seq;
    base = st_sector(obj, cur == 0 ? 1u : 0u);       /* write the other copy */
    st_buf_obj = ~0u;                                 /* (the read-back below makes it this object again) */
    for (off = 0; off < len; off++)
        st_buf[off] = ((const uint8_t *)src)[off];    /* the driver wants RAM sources */
    if ((rc = st_erase(base)) != 0)
        return rc;
    for (off = 0; off < len; off += 256u) {
        uint32_t n = len - off > 256u ? 256u : len - off;
        if ((rc = st_prog(base + ST_PAYLOAD_OFF + off, st_buf + off, n)) != 0)
            return rc;
    }
    h.magic = ST_MAGIC;
    h.type = (uint16_t)obj;
    h.slot = (uint16_t)(cur == 0 ? 1 : 0);
    h.seq = seq + 1u;
    h.len = len;
    h.crc = st_crc32(st_buf, len);
    h.rsv[0] = h.rsv[1] = 0xFFFFFFFFu;
    h.hcrc = st_crc32(&h, sizeof h - 4u);
    if ((rc = st_prog(base, &h, sizeof h)) != 0)       /* the commit record, last */
        return rc;
    {   /* read back: a write-protected or failing part must not report SAVED */
        st_hdr_t chk;
        uint32_t c = cur == 0 ? 1u : 0u;
        if (st_head(obj, c, &chk) || memcmp(&chk, &h, sizeof h) || st_body(obj, c, &chk))   /* the whole record */
            return -7;
    }
    return 0;
}

#if BOARD_SMK37
/* Two firmwares on the SMK-37 Pro (e.g. Felucca and Jangada) share [0x9D000, 0xB1000) and [0xB1000, 0xBB000) and both
 * use ST_MAGIC ("FELU"), while their settings, projects and preset records have different layouts. Sector 0xAF000
 * carries a 16-byte owner tag: if it is not ours at boot, our object sectors are erased and
 * the tag is written, so switching firmware starts with a clean store. USRTRIM (0xC1000) and USRFLASH
 * (0xC2000..0xE9FFF) are not touched here. */
#ifndef FELUCCA_DATA_UNTAGGED_OK
#define FELUCCA_DATA_UNTAGGED_OK 0               /* 0: untagged 0xAF000 also clears */
#endif
static const uint8_t ST_OWNER_TAG[16] = "SMK37DATAJANGADA";
static uint8_t st_owner_cleared;

/* The stock firmware (SMK-37 Pro V016) keeps its mapping in USRFLASH (0xC2000..0xEAFFF): global settings at 0xC2000
 * (134 B, magic 0x3AA3), presets 0..7 at 0xC3000 + n * 0x5000 (10723 B in 3 sectors + 2 erased sectors each), and an
 * 8-byte "usrdata\0" marker at 0xEAFF8 (inside FL_STOCK, 0xEA000): the stock boot checks only that marker and skips its
 * factory init when it is there. While all of those sectors still look like the stock mapping, we leave 0xEA000 alone,
 * so a user who never writes into USRFLASH can roll back to V016 with their stock presets intact. Before our first
 * erase in USRFLASH (or if 0xC2000..0xE9FFF already holds non-stock data under a leftover marker), 0xEA000 is erased so V016
 * re-inits cleanly on rollback instead of reading our data as its presets. */
static int st_stock_tagged(void)
{
    static const uint8_t TAG[8] = {'u', 's', 'r', 'd', 'a', 't', 'a', 0};
    uint8_t t[8];
    uint32_t i;
    if (st_read(FL_STOCKTAG_OFF, t, 8))
        return 0;
    for (i = 0; i < 8u; i++)
        if (t[i] != TAG[i])
            return 0;
    return 1;
}

static int st_stock_intact(void)                /* the marker over the stock layout */
{
    uint8_t b[8];
    uint32_t n, k, i, ff;
    if (!st_stock_tagged() || st_read(FL_SMP_LO, b, 2) || b[0] != 0xA3u || b[1] != 0x3Au)
        return 0;
    for (n = 0; n < 8u; n++)                    /* each preset: its head written, its last two sectors erased */
        for (k = 0; k < 3u; k++) {
            if (st_read(FL_SMP_LO + 0x1000u + n * 0x5000u + (k ? 0x2000u + k * 0x1000u : 0u), b, 8))
                return 0;
            for (ff = 1, i = 0; i < 8u; i++)
                ff &= b[i] == 0xFFu;
            if (ff != (k != 0u))
                return 0;
        }
    return 1;
}

static void st_stock_release(void)              /* erase the marker's sector, once: later calls find no marker */
{
    if (st_stock_tagged())
        (void)st_erase(FL_STOCKTAG_LO);
}

static inline int st_in_usrflash(uint32_t off) { return off >= FL_SMP_LO && off < FL_SMP_HI; }

static void st_owner_check(void)
{
    uint8_t tag[16];
    uint32_t off, i, blank = 1;
    if (!st_stock_intact())
        st_stock_release();                     /* the marker over anything but the stock mapping: let it rebuild */
    if (st_read(ST_OWNER_OFF, tag, sizeof tag))
        return;
    if (!memcmp(tag, ST_OWNER_TAG, sizeof tag))
        return;
    for (i = 0; i < sizeof tag; i++)
        blank &= tag[i] == 0xFFu;
    if (!blank || !FELUCCA_DATA_UNTAGGED_OK) {
        for (off = ST_SMK_BASE; off < ST_OWNER_OFF; off += ST_SECTOR)
            (void)st_erase(off);
        for (off = ST_SMK_EXT; off < ST_SMK_EXT + 3u * 2u * ST_SECTOR; off += ST_SECTOR)
            (void)st_erase(off);
        st_owner_cleared = 1;
    }
    (void)st_erase(ST_OWNER_OFF);
    (void)st_prog(ST_OWNER_OFF, ST_OWNER_TAG, sizeof ST_OWNER_TAG);
}
#endif
