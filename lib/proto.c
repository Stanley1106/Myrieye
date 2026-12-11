#include "myrieye/proto.h"

#include <errno.h>
#include <string.h>

#include "myrieye/crc32.h"

struct op_info {
    uint16_t op;
    uint32_t max_body;
    const char *name;
};

static const struct op_info op_table[] = {
#define MY_X_INFO(n, v, m) {v, m, #n},
    MY_OPCODES(MY_X_INFO)
#undef MY_X_INFO
};

static const struct op_info *op_find(uint16_t op)
{
    for (size_t i = 0; i < sizeof op_table / sizeof op_table[0]; i++)
        if (op_table[i].op == op)
            return &op_table[i];
    return NULL;
}

const char *my_op_name(uint16_t op)
{
    const struct op_info *i = op_find(op);
    return i ? i->name : "UNKNOWN";
}

uint32_t my_op_max_body(uint16_t op)
{
    const struct op_info *i = op_find(op);
    return i ? i->max_body : MY_MAX_BODY;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t get32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t body_limit(uint16_t op)
{
    uint32_t m = my_op_max_body(op);
    return m < MY_MAX_BODY ? m : MY_MAX_BODY;
}

int my_frame_encode(struct my_buf *out, uint16_t opcode, uint8_t flags, uint32_t req_id,
                    const void *body, uint32_t body_len)
{
    if (body_len > body_limit(opcode)) {
        errno = EMSGSIZE;
        return -1;
    }
    uint8_t *p = my_buf_reserve(out, MY_HDR_LEN + (size_t)body_len);
    if (!p)
        return -1;
    put16(p, MY_MAGIC);
    p[2] = MY_VERSION;
    p[3] = flags;
    put16(p + 4, opcode);
    put16(p + 6, 0);
    put32(p + 8, req_id);
    put32(p + 12, body_len);
    put32(p + 16, 0);
    if (body_len)
        memcpy(p + MY_HDR_LEN, body, body_len);
    uint32_t crc = my_crc32(0, p, MY_HDR_LEN + (size_t)body_len);
    put32(p + 16, crc);
    my_buf_commit(out, MY_HDR_LEN + (size_t)body_len);
    return 0;
}

int my_frame_parse(const uint8_t *data, size_t len, struct my_hdr *hdr, const uint8_t **body,
                   size_t *frame_len)
{
    if (len < MY_HDR_LEN)
        return MY_PARSE_NEED_MORE;
    if (get16(data) != MY_MAGIC)
        return MY_PARSE_BAD_MAGIC;
    if (data[2] != MY_VERSION)
        return MY_PARSE_BAD_VERSION;
    if (get16(data + 6) != 0)
        return MY_PARSE_BAD_RESERVED;
    uint16_t op = get16(data + 4);
    uint32_t blen = get32(data + 12);
    if (blen > body_limit(op))
        return MY_PARSE_TOO_LARGE;
    size_t total = MY_HDR_LEN + (size_t)blen;
    if (len < total)
        return MY_PARSE_NEED_MORE;
    static const uint8_t zero[4];
    uint32_t crc = my_crc32(0, data, 16);
    crc = my_crc32(crc, zero, 4);
    crc = my_crc32(crc, data + MY_HDR_LEN, blen);
    if (crc != get32(data + 16))
        return MY_PARSE_BAD_CRC;
    hdr->opcode = op;
    hdr->flags = data[3];
    hdr->req_id = get32(data + 8);
    hdr->body_len = blen;
    *body = data + MY_HDR_LEN;
    *frame_len = total;
    return MY_PARSE_OK;
}

const char *my_parse_strerror(int rc)
{
    switch (rc) {
    case MY_PARSE_OK:
        return "ok";
    case MY_PARSE_NEED_MORE:
        return "need more";
    case MY_PARSE_BAD_MAGIC:
        return "bad magic";
    case MY_PARSE_BAD_VERSION:
        return "bad version";
    case MY_PARSE_BAD_RESERVED:
        return "bad reserved";
    case MY_PARSE_TOO_LARGE:
        return "too large";
    case MY_PARSE_BAD_CRC:
        return "bad crc";
    default:
        return "unknown";
    }
}

static void wr_raw(struct my_wr *w, const void *p, size_t n)
{
    if (w->err)
        return;
    if (my_buf_append(w->b, p, n) != 0)
        w->err = errno ? errno : ENOBUFS;
}

void my_wr_u8(struct my_wr *w, uint8_t v)
{
    wr_raw(w, &v, 1);
}

void my_wr_u16(struct my_wr *w, uint16_t v)
{
    uint8_t b[2];
    put16(b, v);
    wr_raw(w, b, 2);
}

void my_wr_u32(struct my_wr *w, uint32_t v)
{
    uint8_t b[4];
    put32(b, v);
    wr_raw(w, b, 4);
}

void my_wr_u64(struct my_wr *w, uint64_t v)
{
    my_wr_u32(w, (uint32_t)(v >> 32));
    my_wr_u32(w, (uint32_t)v);
}

void my_wr_str(struct my_wr *w, const char *s)
{
    size_t n = strlen(s);
    if (n > UINT16_MAX) {
        if (!w->err)
            w->err = EMSGSIZE;
        return;
    }
    my_wr_u16(w, (uint16_t)n);
    wr_raw(w, s, n);
}

void my_wr_bytes(struct my_wr *w, const void *p, uint32_t n)
{
    my_wr_u32(w, n);
    wr_raw(w, p, n);
}

void my_rd_init(struct my_rd *r, const uint8_t *p, size_t len)
{
    r->p = p;
    r->len = len;
    r->off = 0;
    r->err = 0;
}

static const uint8_t *rd_take(struct my_rd *r, size_t n)
{
    if (r->err || n > r->len - r->off) {
        r->err = EPROTO;
        return NULL;
    }
    const uint8_t *p = r->p + r->off;
    r->off += n;
    return p;
}

uint8_t my_rd_u8(struct my_rd *r)
{
    const uint8_t *p = rd_take(r, 1);
    return p ? p[0] : 0;
}

uint16_t my_rd_u16(struct my_rd *r)
{
    const uint8_t *p = rd_take(r, 2);
    return p ? get16(p) : 0;
}

uint32_t my_rd_u32(struct my_rd *r)
{
    const uint8_t *p = rd_take(r, 4);
    return p ? get32(p) : 0;
}

uint64_t my_rd_u64(struct my_rd *r)
{
    uint64_t hi = my_rd_u32(r);
    uint64_t lo = my_rd_u32(r);
    return r->err ? 0 : (hi << 32) | lo;
}

void my_rd_str(struct my_rd *r, char *dst, size_t dstsz)
{
    if (dstsz)
        dst[0] = '\0';
    uint16_t n = my_rd_u16(r);
    const uint8_t *p = rd_take(r, n);
    if (!p)
        return;
    if ((size_t)n >= dstsz || memchr(p, '\0', n)) {
        r->err = EPROTO;
        return;
    }
    memcpy(dst, p, n);
    dst[n] = '\0';
}

const uint8_t *my_rd_bytes(struct my_rd *r, uint32_t *n, uint32_t max)
{
    *n = my_rd_u32(r);
    if (r->err)
        return NULL;
    if (*n > max) {
        r->err = EPROTO;
        return NULL;
    }
    return rd_take(r, *n);
}
