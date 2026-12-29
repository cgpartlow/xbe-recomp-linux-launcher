#define _FILE_OFFSET_BITS 64
#include "disc.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* XDVDFS: a volume descriptor at sector 32 of the game partition, then each folder is a table of entries forming a
 * binary tree by name. A plain image starts at the partition; a full dump has it further in. */
#define SECTOR 2048
#define MAX_FILE (64u << 20)
static const uint64_t PARTITIONS[] = { 0, 0x18300000 };

static uint32_t le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static unsigned char *read_at(FILE *f, uint64_t at, uint32_t n)
{
    unsigned char *d = malloc((size_t)n + 1);
    if (!d || fseeko(f, (off_t)at, SEEK_SET) || fread(d, 1, n, f) != n) { free(d); return NULL; }
    return d;
}

bool is_iso(const char *p)
{
    size_t n = strlen(p);
    return n > 4 && !strcasecmp(p + n - 4, ".iso");
}

static bool find(const unsigned char *t, uint32_t size, uint32_t at, const char *name, int depth,
                 uint32_t *sector, uint32_t *len)
{
    if (depth > 64 || at + 14 > size) return false;
    const unsigned char *e = t + at;
    uint32_t left = e[0] | e[1] << 8, right = e[2] | e[3] << 8;
    if (left == 0xffff) return false;            /* padding */
    if (at + 14 + e[13] > size) return false;
    if (e[13] == strlen(name) && !strncasecmp((const char *)e + 14, name, e[13])) {
        *sector = le32(e + 4);
        *len = le32(e + 8);
        return true;
    }
    return (left && find(t, size, left * 4, name, depth + 1, sector, len)) ||
           (right && right != 0xffff && find(t, size, right * 4, name, depth + 1, sector, len));
}

unsigned char *disc_read(const char *iso, const char *name, size_t *len)
{
    FILE *f = fopen(iso, "rb");
    unsigned char *out = NULL;
    if (!f) return NULL;
    for (size_t i = 0; !out && i < sizeof PARTITIONS / sizeof *PARTITIONS; i++) {
        uint64_t base = PARTITIONS[i];
        unsigned char *v = read_at(f, base + 32 * SECTOR, 28);
        if (v && !memcmp(v, "MICROSOFT*XBOX*MEDIA", 20)) {
            uint32_t rs = le32(v + 20), rn = le32(v + 24), s, n;
            unsigned char *t = rn && rn <= MAX_FILE ? read_at(f, base + (uint64_t)rs * SECTOR, rn) : NULL;
            if (t && find(t, rn, 0, name, 0, &s, &n) && n <= MAX_FILE) {
                out = read_at(f, base + (uint64_t)s * SECTOR, n);
                if (out) *len = n;
            }
            free(t);
        }
        free(v);
    }
    fclose(f);
    return out;
}
