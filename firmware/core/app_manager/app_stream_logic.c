#include "app_manager/app_stream_logic.h"

#include <string.h>

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void copy_cstr(char *dst, size_t dst_sz, const uint8_t *src, size_t src_len) {
    size_t max_c = dst_sz - 1U;
    if (src_len < max_c) max_c = src_len;
    size_t i = 0U;
    while (i < max_c && src[i] != '\0') {
        unsigned char c = src[i];
        dst[i] = (c >= 0x20U && c <= 0x7EU) ? (char)c : '?';
        i++;
    }
    dst[i] = '\0';
}

static rlp_str_err_t fail(rlp_stream_t *s, rlp_str_err_t err) {
    s->state = RLP_STR_ST_ERROR;
    s->err = err;
    return err;
}

static bool emit_app(rlp_stream_t *s, const uint8_t *data, size_t len) {
    if (len == 0U) return true;
    if (s->cbs.on_write_app && !s->cbs.on_write_app(s->user, s->app_pos, data, len)) {
        fail(s, RLP_STR_ERR_ABORTED);
        return false;
    }
    s->app_pos += (uint32_t)len;
    return true;
}

static bool parse_app_hdr_buf(rlp_stream_t *s) {
    const uint8_t *b = s->buf;
    if (b[0] != RLP_STR_IMG_MAGIC) {
        fail(s, RLP_STR_ERR_DAMAGED);
        return false;
    }
    if (rd_le16(b + 12U) != RLP_STR_CHIP) {
        fail(s, RLP_STR_ERR_WRONG_CHIP);
        return false;
    }
    const uint8_t *desc = b + RLP_STR_APP_DESC_OFF;
    if (rd_le32(desc) != RLP_STR_APP_DESC_MAGIC) {
        fail(s, RLP_STR_ERR_DAMAGED);
        return false;
    }

    uint8_t seg_count = b[1];
    uint8_t hash_app = b[23];
    if (seg_count == 0U || seg_count > 16U || hash_app > 1U) {
        fail(s, RLP_STR_ERR_DAMAGED);
        return false;
    }

    uint32_t seg0_len = rd_le32(b + 24U + 4U);
    /* First segment must hold the 256-byte app descriptor (or be bounded by part size). */
    if (seg0_len < 256U) {
        fail(s, RLP_STR_ERR_DAMAGED);
        return false;
    }
    if (s->hdr.app_part_size > 0U) {
        if (s->hdr.app_part_size < RLP_STR_HDR_MIN_LEN ||
            seg0_len > s->hdr.app_part_size - 32U) {
            fail(s, RLP_STR_ERR_DAMAGED);
            return false;
        }
    } else if (seg0_len > UINT32_MAX - 32U) {
        fail(s, RLP_STR_ERR_DAMAGED);
        return false;
    }

    copy_cstr(s->hdr.app_version, sizeof(s->hdr.app_version), desc + 16U, 32U);
    copy_cstr(s->hdr.app_name, sizeof(s->hdr.app_name), desc + 48U, 32U);
    memcpy(s->hdr.elf_sha256, desc + 144U, RLP_STR_SHA256_LEN);
    s->hdr.hash_appended = (hash_app == 1U);
    s->seg_count = seg_count;
    s->seg_idx = 0U;
    s->seg_rem = seg0_len - 256U;
    s->app_pos = 0U;
    return true;
}

static bool begin_app_tail(rlp_stream_t *s) {
    uint32_t rem = (s->app_pos + 1U) % 16U;
    uint32_t pad = rem ? (16U - rem) : 0U;
    uint32_t tail = 1U + pad + (s->hdr.hash_appended ? RLP_STR_SHA256_LEN : 0U);
    if (s->hdr.app_part_size > 0U && tail > s->hdr.app_part_size - s->app_pos) {
        fail(s, RLP_STR_ERR_DAMAGED);
        return false;
    }
    if (s->app_pos > UINT32_MAX - tail) {
        fail(s, RLP_STR_ERR_DAMAGED);
        return false;
    }
    s->tail_rem = tail;
    s->state = RLP_STR_ST_APP_TAIL;
    return true;
}

static bool begin_next_segment_or_tail(rlp_stream_t *s) {
    s->seg_idx++;
    if (s->seg_idx >= s->seg_count) {
        return begin_app_tail(s);
    }
    if (s->hdr.app_part_size > 0U && 8U > s->hdr.app_part_size - s->app_pos) {
        fail(s, RLP_STR_ERR_DAMAGED);
        return false;
    }
    s->buf_pos = 0U;
    s->state = RLP_STR_ST_APP_SEG_HDR;
    return true;
}

static bool start_app_body(rlp_stream_t *s) {
    if (!parse_app_hdr_buf(s)) return false;
    if (!s->hdr_emitted) {
        s->hdr_emitted = true;
        if (s->cbs.on_header && !s->cbs.on_header(s->user, &s->hdr)) {
            fail(s, RLP_STR_ERR_ABORTED);
            return false;
        }
    }
    if (!emit_app(s, s->buf, RLP_STR_HDR_MIN_LEN)) return false;
    if (s->seg_rem > 0U) {
        s->state = RLP_STR_ST_APP_SEG_DATA;
        return true;
    }
    return begin_next_segment_or_tail(s);
}

static void sort_data_parts(rlp_str_header_t *h) {
    for (uint8_t i = 1U; i < h->data_count; ++i) {
        rlp_str_data_part_t key = h->data[i];
        uint8_t j = i;
        while (j > 0U && h->data[j - 1U].file_offset > key.file_offset) {
            h->data[j] = h->data[j - 1U];
            j--;
        }
        h->data[j] = key;
    }
}

static bool finalize_table(rlp_stream_t *s) {
    if (!s->have_app) {
        fail(s, RLP_STR_ERR_NO_APP);
        return false;
    }
    uint32_t app_off = s->hdr.app_file_offset;
    uint32_t app_sz = s->hdr.app_part_size;
    if (app_off < s->tbl_end_off || app_off < s->file_pos) {
        fail(s, RLP_STR_ERR_BAD_TABLE);
        return false;
    }
    if (app_sz < RLP_STR_HDR_MIN_LEN || app_sz > UINT32_MAX - app_off) {
        fail(s, RLP_STR_ERR_BAD_TABLE);
        return false;
    }
    uint32_t app_end = app_off + app_sz;

    /* Sort data partitions by file offset and reject layouts before/overlapping the app. */
    sort_data_parts(&s->hdr);
    uint32_t prev_end = app_end;
    for (uint8_t i = 0U; i < s->hdr.data_count; ++i) {
        rlp_str_data_part_t *d = &s->hdr.data[i];
        if (d->file_offset < prev_end || d->size > UINT32_MAX - d->file_offset) {
            fail(s, RLP_STR_ERR_BAD_TABLE);
            return false;
        }
        prev_end = d->file_offset + d->size;
    }

    s->hdr.kind = RLP_STR_KIND_FULL_FLASH;
    s->buf_pos = 0U;
    s->state = (s->file_pos == app_off) ? RLP_STR_ST_APP_HDR : RLP_STR_ST_SKIP_APP;
    return true;
}

static bool process_table_entry(rlp_stream_t *s) {
    const uint8_t *ent = s->buf;
    if ((ent[0] == 0xFFU && ent[1] == 0xFFU) ||
        (ent[0] == 0xEBU && ent[1] == 0xEBU)) {
        return finalize_table(s);
    }
    if (ent[0] != 0xAAU || ent[1] != 0x50U) {
        fail(s, (s->tbl_idx == 0U) ? RLP_STR_ERR_NOT_APP : RLP_STR_ERR_BAD_TABLE);
        return false;
    }

    uint8_t ptype = ent[2];
    uint8_t subtype = ent[3];
    uint32_t poff = rd_le32(ent + 4U);
    uint32_t psize = rd_le32(ent + 8U);

    if (ptype == 0x00U) {
        uint8_t prio = (subtype == 0x00U) ? 3U : (subtype == 0x10U) ? 2U : 1U;
        if (!s->have_app || prio > s->best_prio ||
            (prio == s->best_prio && poff < s->hdr.app_file_offset)) {
            s->have_app = true;
            s->best_prio = prio;
            s->hdr.app_file_offset = poff;
            s->hdr.app_part_size = psize;
            s->hdr.kept = memcmp(ent + 12U, RLP_STR_KEPT_LABEL, sizeof(RLP_STR_KEPT_LABEL)) == 0;
        }
    } else if (ptype == 0x01U &&
               (subtype == 0x81U || subtype == 0x82U || subtype == 0x83U) &&
               psize > 0U && s->hdr.data_count < RLP_SPACE_MAX_DATA) {
        rlp_str_data_part_t *d = &s->hdr.data[s->hdr.data_count++];
        d->subtype = subtype;
        d->file_offset = poff;
        d->size = psize;
        copy_cstr(d->label, sizeof(d->label), ent + 12U, RLP_SPACE_LABEL_MAX);
    }

    s->tbl_idx++;
    s->tbl_end_off = s->file_pos;
    if (s->tbl_idx >= RLP_STR_PART_MAX_ENTRIES) {
        return finalize_table(s);
    }
    return true;
}

static void advance_after_app(rlp_stream_t *s) {
    s->app_len = s->app_pos;
    s->app_done = true;
    s->data_idx = 0U;
    s->data_pos = 0U;
    if (s->hdr.kind == RLP_STR_KIND_FULL_FLASH && s->hdr.data_count > 0U) {
        s->state = RLP_STR_ST_DATA_SKIP;
    } else {
        s->state = RLP_STR_ST_DRAIN;
    }
}

void rlp_stream_init(rlp_stream_t *s, const rlp_str_cbs_t *cbs, void *user) {
    memset(s, 0, sizeof(*s));
    if (cbs) s->cbs = *cbs;
    s->user = user;
    s->state = RLP_STR_ST_START;
    s->err = RLP_STR_OK;
}

rlp_str_err_t rlp_stream_feed(rlp_stream_t *s, const uint8_t *data, size_t len) {
    if (!s || (!data && len > 0U)) return RLP_STR_ERR_DAMAGED;
    if (s->state == RLP_STR_ST_ERROR) return s->err;

    size_t pos = 0U;
    while (pos < len) {
        size_t avail = len - pos;
        const uint8_t *p = data + pos;

        switch (s->state) {
        case RLP_STR_ST_START: {
            size_t need = RLP_STR_HDR_MIN_LEN - s->buf_pos;
            size_t take = (avail < need) ? avail : need;
            memcpy(s->buf + s->buf_pos, p, take);
            s->buf_pos += (uint32_t)take;
            s->file_pos += (uint32_t)take;
            pos += take;
            if (s->buf_pos == RLP_STR_HDR_MIN_LEN) {
                if (s->buf[0] == RLP_STR_IMG_MAGIC &&
                    rd_le32(s->buf + RLP_STR_APP_DESC_OFF) == RLP_STR_APP_DESC_MAGIC) {
                    s->hdr.kind = RLP_STR_KIND_PLAIN;
                    s->hdr.app_file_offset = 0U;
                    s->hdr.app_part_size = 0U;
                    if (!start_app_body(s)) return s->err;
                } else {
                    s->buf_pos = 0U;
                    s->state = RLP_STR_ST_SKIP_TABLE;
                }
            }
            break;
        }
        case RLP_STR_ST_SKIP_TABLE: {
            uint32_t skip = RLP_STR_PART_TABLE_OFF - s->file_pos;
            size_t take = (avail < skip) ? avail : skip;
            s->file_pos += (uint32_t)take;
            pos += take;
            if (s->file_pos == RLP_STR_PART_TABLE_OFF) {
                s->buf_pos = 0U;
                s->tbl_idx = 0U;
                s->tbl_end_off = RLP_STR_PART_TABLE_OFF;
                s->state = RLP_STR_ST_READ_TABLE;
            }
            break;
        }
        case RLP_STR_ST_READ_TABLE: {
            size_t need = RLP_STR_PART_ENTRY_SIZE - s->buf_pos;
            size_t take = (avail < need) ? avail : need;
            memcpy(s->buf + s->buf_pos, p, take);
            s->buf_pos += (uint32_t)take;
            s->file_pos += (uint32_t)take;
            pos += take;
            if (s->buf_pos == RLP_STR_PART_ENTRY_SIZE) {
                s->buf_pos = 0U;
                if (!process_table_entry(s)) return s->err;
            }
            break;
        }
        case RLP_STR_ST_SKIP_APP: {
            uint32_t skip = s->hdr.app_file_offset - s->file_pos;
            size_t take = (avail < skip) ? avail : skip;
            s->file_pos += (uint32_t)take;
            pos += take;
            if (s->file_pos == s->hdr.app_file_offset) {
                s->buf_pos = 0U;
                s->state = RLP_STR_ST_APP_HDR;
            }
            break;
        }
        case RLP_STR_ST_APP_HDR: {
            size_t need = RLP_STR_HDR_MIN_LEN - s->buf_pos;
            size_t take = (avail < need) ? avail : need;
            memcpy(s->buf + s->buf_pos, p, take);
            s->buf_pos += (uint32_t)take;
            s->file_pos += (uint32_t)take;
            pos += take;
            if (s->buf_pos == RLP_STR_HDR_MIN_LEN) {
                if (!start_app_body(s)) return s->err;
            }
            break;
        }
        case RLP_STR_ST_APP_SEG_DATA: {
            size_t take = (avail < s->seg_rem) ? avail : s->seg_rem;
            if (!emit_app(s, p, take)) return s->err;
            s->seg_rem -= (uint32_t)take;
            s->file_pos += (uint32_t)take;
            pos += take;
            if (s->seg_rem == 0U) {
                if (!begin_next_segment_or_tail(s)) return s->err;
            }
            break;
        }
        case RLP_STR_ST_APP_SEG_HDR: {
            size_t need = 8U - s->buf_pos;
            size_t take = (avail < need) ? avail : need;
            memcpy(s->buf + s->buf_pos, p, take);
            s->buf_pos += (uint32_t)take;
            s->file_pos += (uint32_t)take;
            pos += take;
            if (s->buf_pos == 8U) {
                uint32_t seg_len = rd_le32(s->buf + 4U);
                if (!emit_app(s, s->buf, 8U)) return s->err;
                if (s->hdr.app_part_size > 0U && seg_len > s->hdr.app_part_size - s->app_pos) {
                    return fail(s, RLP_STR_ERR_DAMAGED);
                }
                if (seg_len > UINT32_MAX - s->app_pos) {
                    return fail(s, RLP_STR_ERR_DAMAGED);
                }
                s->seg_rem = seg_len;
                if (s->seg_rem > 0U) {
                    s->state = RLP_STR_ST_APP_SEG_DATA;
                } else {
                    if (!begin_next_segment_or_tail(s)) return s->err;
                }
            }
            break;
        }
        case RLP_STR_ST_APP_TAIL: {
            size_t take = (avail < s->tail_rem) ? avail : s->tail_rem;
            if (!emit_app(s, p, take)) return s->err;
            s->tail_rem -= (uint32_t)take;
            s->file_pos += (uint32_t)take;
            pos += take;
            if (s->tail_rem == 0U) {
                advance_after_app(s);
            }
            break;
        }
        case RLP_STR_ST_DATA_SKIP: {
            const rlp_str_data_part_t *d = &s->hdr.data[s->data_idx];
            if (s->file_pos < d->file_offset) {
                uint32_t skip = d->file_offset - s->file_pos;
                size_t take = (avail < skip) ? avail : skip;
                s->file_pos += (uint32_t)take;
                pos += take;
            }
            if (s->file_pos == d->file_offset) {
                s->data_pos = 0U;
                s->state = RLP_STR_ST_DATA_READ;
            }
            break;
        }
        case RLP_STR_ST_DATA_READ: {
            const rlp_str_data_part_t *d = &s->hdr.data[s->data_idx];
            uint32_t rem = d->size - s->data_pos;
            size_t take = (avail < rem) ? avail : rem;
            if (take > 0U && s->cbs.on_write_data &&
                !s->cbs.on_write_data(s->user, s->data_idx, s->data_pos, p, take)) {
                return fail(s, RLP_STR_ERR_ABORTED);
            }
            s->data_pos += (uint32_t)take;
            s->data_written[s->data_idx] = s->data_pos;
            s->file_pos += (uint32_t)take;
            pos += take;
            if (s->data_pos == d->size) {
                s->data_idx++;
                s->state = (s->data_idx < s->hdr.data_count)
                               ? RLP_STR_ST_DATA_SKIP
                               : RLP_STR_ST_DRAIN;
            }
            break;
        }
        case RLP_STR_ST_DRAIN:
            s->file_pos += (uint32_t)avail;
            pos = len;
            break;
        case RLP_STR_ST_ERROR:
        default:
            return s->err;
        }
    }
    return RLP_STR_OK;
}

rlp_str_err_t rlp_stream_finish(rlp_stream_t *s) {
    if (!s) return RLP_STR_ERR_DAMAGED;
    if (s->state == RLP_STR_ST_ERROR) return s->err;
    if (!s->app_done) {
        if (s->state == RLP_STR_ST_START || s->state == RLP_STR_ST_SKIP_TABLE ||
            s->state == RLP_STR_ST_READ_TABLE) {
            return fail(s, RLP_STR_ERR_NOT_APP);
        }
        return fail(s, RLP_STR_ERR_TRUNCATED);
    }
    if (!s->done_emitted) {
        s->done_emitted = true;
        if (s->cbs.on_done && !s->cbs.on_done(s->user, s->app_len, s->data_written)) {
            return fail(s, RLP_STR_ERR_ABORTED);
        }
    }
    return RLP_STR_OK;
}

const char *rlp_stream_err_str(rlp_str_err_t err) {
    switch (err) {
        case RLP_STR_OK:             return "OK";
        case RLP_STR_ERR_NOT_APP:    return "Not an ESP32 app";
        case RLP_STR_ERR_WRONG_CHIP: return "Wrong chip (not ESP32)";
        case RLP_STR_ERR_BAD_TABLE:  return "Bad partition table";
        case RLP_STR_ERR_NO_APP:     return "No app in image";
        case RLP_STR_ERR_DAMAGED:    return "Damaged app image";
        case RLP_STR_ERR_TRUNCATED:  return "Image file is incomplete";
        case RLP_STR_ERR_ABORTED:    return "Install aborted";
        default:                     return "Unknown image error";
    }
}
