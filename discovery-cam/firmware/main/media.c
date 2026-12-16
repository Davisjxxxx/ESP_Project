#include "media.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

bool wav_parse(const uint8_t *d, size_t len, wav_t *out)
{
    memset(out, 0, sizeof(*out));
    if (len < 44 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) return false;
    bool format_ok = false;
    size_t at = 12;
    while (at + 8 <= len) {
        const size_t size = le32(d + at + 4), body = at + 8, room = len - body;
        if (!memcmp(d + at, "fmt ", 4)) {
            if (size < 16 || size > room) return false;
            const uint16_t tag = le16(d + body);
            out->channels = le16(d + body + 2);
            out->rate = le32(d + body + 4);
            format_ok = (tag == 1 || tag == 0xFFFE) && le16(d + body + 14) == 16 &&
                        (out->channels == 1 || out->channels == 2) && out->rate >= 8000 && out->rate <= 48000;
        } else if (!memcmp(d + at, "data", 4)) {
            if (!format_ok) return false;
            out->pcm = d + body;
            out->bytes = size < room ? size : room;  // tolerate streams with a wrong length
            out->bytes -= out->bytes % (2 * out->channels);
            return out->bytes > 0;
        }
        if (size > room) return false;
        at = body + size + (size & 1);
    }
    return false;
}

size_t cues_parse(const char *s, cue_t *out, size_t max)
{
    size_t n = 0;
    while (*s && n < max) {
        while (*s == ' ') s++;
        if (!isdigit((unsigned char)*s)) break;
        char *end;
        out[n].ms = strtoul(s, &end, 10);
        const size_t len = strcspn(end, " ");
        if (len == 0 || len >= sizeof(out[n].value)) break;
        if (n && out[n].ms <= out[n - 1].ms) break;
        memcpy(out[n].value, end, len);
        out[n++].value[len] = 0;
        s = end + len;
    }
    return n;
}

int cues_at(const cue_t *cues, size_t count, uint32_t ms)
{
    int low = 0, high = (int)count;
    while (low < high) {
        const int mid = (low + high) / 2;
        if (cues[mid].ms <= ms) low = mid + 1;
        else high = mid;
    }
    return low - 1;
}

bool jpeg_size(const uint8_t *d, size_t len, int *w, int *h)
{
    if (len < 4 || d[0] != 0xFF || d[1] != 0xD8) return false;
    size_t at = 2;
    while (at + 9 < len) {
        if (d[at] != 0xFF) return false;
        const uint8_t marker = d[at + 1];
        if (marker == 0xFF) { at++; continue; }
        if (marker == 0xC0 || marker == 0xC1) {
            *h = d[at + 5] << 8 | d[at + 6];
            *w = d[at + 7] << 8 | d[at + 8];
            return *w > 0 && *h > 0;
        }
        if (marker == 0xC2 || marker == 0xDA) return false;  // progressive, or no size before the image data
        const size_t size = d[at + 2] << 8 | d[at + 3];
        if (size < 2) return false;
        at += 2 + size;
    }
    return false;
}

bool png_size(const uint8_t *d, size_t len, uint32_t *w, uint32_t *h)
{
    static const uint8_t magic[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (len < 33 || memcmp(d, magic, 8) || memcmp(d + 12, "IHDR", 4)) return false;
    *w = be32(d + 16);
    *h = be32(d + 20);
    return *w && *h;
}

void jpeg_turn_tag(int turn, uint8_t out[TURN_TAG_BYTES])
{
    static const uint8_t tag[TURN_TAG_BYTES] = {
        0xFF, 0xD8,                          // start of JPEG
        0xFF, 0xE1, 0, 34,                   // APP1, 34 bytes
        'E', 'x', 'i', 'f', 0, 0, 'I', 'I', 42, 0, 8, 0, 0, 0,
        1, 0,                                // one entry: Orientation, one 16-bit number
        0x12, 0x01, 3, 0, 1, 0, 0, 0, 1, 0, 0, 0,
        0, 0, 0, 0};
    static const uint8_t orientation[4] = {1, 6, 3, 8};
    memcpy(out, tag, sizeof tag);
    out[30] = orientation[turn & 3];
}

size_t mjpeg_frame(const uint8_t *d, size_t len, size_t *resume)
{
    // Inside JPEG image data 0xFF is always followed by 0x00, so FF D9 can only be the real end.
    size_t i = *resume < 2 ? 2 : *resume;
    while (i + 1 < len) {
        const uint8_t *hit = memchr(d + i, 0xFF, len - 1 - i);
        if (!hit) { i = len - 1; break; }
        i = hit - d;
        if (d[i + 1] == 0xD9) { *resume = 0; return i + 2; }
        i++;
    }
    *resume = i;
    return 0;
}

void label_from_filename(const char *name, char *out, size_t size)
{
    const char *start = name;
    while (isdigit((unsigned char)*start)) start++;
    if (start == name || (*start != '_' && *start != '-' && *start != ' ')) start = name;
    else start++;
    const char *dot = strrchr(start, '.');
    size_t len = dot ? (size_t)(dot - start) : strlen(start);
    if (len >= size) len = size - 1;
    memcpy(out, start, len);
    out[len] = 0;
    for (char *c = out; *c; c++) if (*c == '_') *c = ' ';
}
