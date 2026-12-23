#include "app_manager/app_space_logic.h"

#include <string.h>

#define SECTOR        0x1000U
#define ENTRY_LEN     32U
#define TYPE_APP      0x00U
#define TYPE_DATA     0x01U
#define PLAN_MAGIC    0x53U
#define PLAN_VERSION  1U
#define PLAN_VER_NVS  2U /* Version 1 plus the app's own settings partition */
#define PLAN_VER_WIDE 3U /* Version 2 for a large app */
#define PLAN_ITEM_LEN (RLP_SPACE_LABEL_MAX + 6U)

static bool data_ok(const rlp_space_data_t *d) {
    if (d->subtype < 0x81U || d->subtype > 0x83U || d->size == 0U) return false;
    const size_t len = strnlen(d->label, sizeof(d->label));
    if (len == 0U || len > RLP_SPACE_LABEL_MAX) return false;
    /* The launcher finds its own parts by these names. */
    static const char *const kReserved[] = { "nvs", "phy_init", "otadata", "ota_0", "ota_1", "seerfs",
                                             RLP_SPACE_HOME_NVS };
    for (size_t i = 0U; i < sizeof(kReserved) / sizeof(kReserved[0]); ++i) {
        if (strcmp(d->label, kReserved[i]) == 0) return false;
    }
    return true;
}

uint32_t rlp_space_nvs_at(const rlp_space_plan_t *plan) {
    return plan->wide ? RLP_WIDE_NVS_OFFSET : RLP_SPACE_NVS_OFFSET;
}

/* End of the data partitions */
static uint32_t data_end(const rlp_space_plan_t *plan) {
    return plan->own_nvs || plan->wide ? rlp_space_nvs_at(plan) : RLP_SPACE_SIZE;
}

/* The part of the app that lies in the launcher's space */
static uint32_t head_of(const rlp_space_plan_t *plan) { return plan->wide ? RLP_WIDE_HEAD : 0U; }

rlp_space_err_t rlp_space_plan(uint32_t app_len, rlp_space_plan_t *plan) {
    if (!plan || app_len == 0U || plan->count > RLP_SPACE_MAX_DATA) return RLP_SPACE_BAD_INPUT;
    const uint32_t all = plan->wide ? RLP_WIDE_SPACE : RLP_SPACE_SIZE;
    if (app_len > all) return RLP_SPACE_APP_TOO_BIG;

    const uint32_t need = (app_len + SECTOR - 1U) & ~(SECTOR - 1U);
    uint32_t room = all - need;
    if (plan->wide && room > RLP_WIDE_NVS_OFFSET) room = RLP_WIDE_NVS_OFFSET;
    uint32_t content = 0U;
    for (uint8_t i = 0U; i < plan->count; ++i) {
        rlp_space_data_t *d = &plan->data[i];
        if (!data_ok(d)) return RLP_SPACE_BAD_INPUT;
        for (uint8_t j = 0U; j < i; ++j) {
            if (strcmp(plan->data[j].label, d->label) == 0) return RLP_SPACE_BAD_INPUT;
        }
        if (!d->has_content) continue;
        if (d->size > RLP_SPACE_SIZE) return RLP_SPACE_DATA_TOO_BIG;
        d->size = (d->size + SECTOR - 1U) & ~(SECTOR - 1U);
        if (d->size > room) return RLP_SPACE_DATA_TOO_BIG;
        room -= d->size;
        content += d->size;
    }

    /* The caller has already written the content in front of the settings partition: it cannot
     * move back. Only an app without content may take that space. */
    if (plan->wide) {
        plan->own_nvs = true; /* Already left out of the space */
    } else if (plan->own_nvs) {
        if (room >= RLP_SPACE_NVS_SIZE) room -= RLP_SPACE_NVS_SIZE;
        else if (content == 0U) plan->own_nvs = false;
        else return RLP_SPACE_DATA_TOO_BIG;
    }

    uint8_t kept = 0U;
    for (uint8_t i = 0U; i < plan->count; ++i) {
        rlp_space_data_t d = plan->data[i];
        if (!d.has_content) {
            if (d.size > room) d.size = room;
            d.size &= ~(SECTOR - 1U);
            if (d.size < RLP_SPACE_DATA_MIN) continue;
            room -= d.size;
        }
        plan->data[kept++] = d;
    }
    for (uint8_t i = kept; i < plan->count; ++i) memset(&plan->data[i], 0, sizeof(plan->data[i]));
    plan->count = kept;

    uint32_t end = data_end(plan);
    for (uint8_t i = kept; i > 0U; --i) {
        end -= plan->data[i - 1U].size;
        plan->data[i - 1U].offset = end;
    }
    plan->app_size = end + head_of(plan);
    return RLP_SPACE_OK;
}

/* A stored plan is used only when it describes exactly the space, without gaps. */
static bool plan_ok(const rlp_space_plan_t *plan) {
    if (!plan || plan->count > RLP_SPACE_MAX_DATA || plan->app_size == 0U || (plan->wide && !plan->own_nvs) ||
        plan->app_size < head_of(plan) || plan->app_size - head_of(plan) > data_end(plan) || (plan->app_size & (SECTOR - 1U)) != 0U) {
        return false;
    }
    uint32_t at = plan->app_size - head_of(plan);
    for (uint8_t i = 0U; i < plan->count; ++i) {
        const rlp_space_data_t *d = &plan->data[i];
        if (!data_ok(d) || d->offset != at || (d->size & (SECTOR - 1U)) != 0U ||
            d->size > data_end(plan) - at) {
            return false;
        }
        for (uint8_t j = 0U; j < i; ++j) {
            if (strcmp(plan->data[j].label, d->label) == 0) return false;
        }
        at += d->size;
    }
    return at == data_end(plan);
}

bool rlp_space_part(const rlp_space_plan_t *plan, uint8_t index, rlp_space_data_t *out) {
    if (!plan || !out) return false;
    if (index < plan->count) {
        *out = plan->data[index];
        return true;
    }
    if (index != plan->count || !plan->own_nvs) return false;
    *out = (rlp_space_data_t){ .label = "nvs", .subtype = 0x02U, .size = RLP_SPACE_NVS_SIZE,
                               .offset = rlp_space_nvs_at(plan) };
    return true;
}

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint8_t *put_entry(uint8_t *p, uint8_t type, uint8_t subtype, uint32_t off, uint32_t size,
                          const char *label) {
    memset(p, 0, ENTRY_LEN);
    p[0] = 0xAAU;
    p[1] = 0x50U;
    p[2] = type;
    p[3] = subtype;
    put32(p + 4, off);
    put32(p + 8, size);
    memcpy(p + 12, label, strnlen(label, RLP_SPACE_LABEL_MAX));
    return p + ENTRY_LEN;
}

bool rlp_space_build_table(const rlp_space_plan_t *plan, rlp_space_md5_fn md5,
                           uint8_t out[RLP_SPACE_TABLE_LEN]) {
    if (!out || !md5 || !plan_ok(plan)) return false;
    memset(out, 0xFF, RLP_SPACE_TABLE_LEN);
    uint8_t *p = out;
    p = put_entry(p, TYPE_DATA, 0x02U, 0x9000U, 0x4000U, plan->own_nvs ? RLP_SPACE_HOME_NVS : "nvs");
    p = put_entry(p, TYPE_DATA, 0x01U, 0xD000U, 0x1000U, "phy_init");
    p = put_entry(p, TYPE_DATA, 0x00U, 0xE000U, 0x2000U, "otadata");
    p = put_entry(p, TYPE_APP, 0x10U, 0x10000U, plan->wide ? plan->app_size : 0x150000U, "ota_0");
    p = plan->wide ? put_entry(p, TYPE_APP, 0x11U, RLP_WIDE_LOADER, 0x10000U, "ota_1")
                   : put_entry(p, TYPE_APP, 0x11U, RLP_SPACE_OFFSET, plan->app_size, "ota_1");
    for (uint8_t i = 0U; i < plan->count; ++i) {
        const rlp_space_data_t *d = &plan->data[i];
        p = put_entry(p, TYPE_DATA, d->subtype, RLP_SPACE_OFFSET + d->offset, d->size, d->label);
    }
    if (plan->own_nvs) {
        p = put_entry(p, TYPE_DATA, 0x02U, RLP_SPACE_OFFSET + rlp_space_nvs_at(plan), RLP_SPACE_NVS_SIZE, "nvs");
    }
    p = put_entry(p, TYPE_DATA, 0x82U, plan->wide ? RLP_WIDE_SEERFS : RLP_HOME_SEERFS, 0x10000U, "seerfs");
    p[0] = 0xEBU;
    p[1] = 0xEBU;
    md5(out, (size_t)(p - out), p + 16);
    return true;
}

size_t rlp_space_encode(const rlp_space_plan_t *plan, uint8_t *out, size_t cap) {
    if (!out || !plan_ok(plan)) return 0U;
    const size_t len = 4U + (size_t)plan->count * PLAN_ITEM_LEN;
    if (cap < len) return 0U;
    memset(out, 0, len);
    out[0] = PLAN_MAGIC;
    out[1] = plan->wide ? PLAN_VER_WIDE : plan->own_nvs ? PLAN_VER_NVS : PLAN_VERSION;
    out[2] = plan->count;
    uint8_t *p = out + 4;
    for (uint8_t i = 0U; i < plan->count; ++i, p += PLAN_ITEM_LEN) {
        const rlp_space_data_t *d = &plan->data[i];
        p[0] = d->subtype;
        p[1] = d->has_content ? 1U : 0U;
        put32(p + 2, d->size);
        memcpy(p + 6, d->label, strnlen(d->label, RLP_SPACE_LABEL_MAX));
    }
    return len;
}

bool rlp_space_decode(const uint8_t *in, size_t len, rlp_space_plan_t *plan) {
    if (!in || !plan || len < 4U || in[0] != PLAN_MAGIC || in[1] < PLAN_VERSION || in[1] > PLAN_VER_WIDE ||
        in[2] > RLP_SPACE_MAX_DATA || len != 4U + (size_t)in[2] * PLAN_ITEM_LEN) {
        return false;
    }
    rlp_space_plan_t r;
    memset(&r, 0, sizeof(r));
    r.count = in[2];
    r.wide = in[1] == PLAN_VER_WIDE;
    r.own_nvs = r.wide || in[1] == PLAN_VER_NVS;
    const uint32_t space = data_end(&r);
    uint32_t total = 0U;
    const uint8_t *p = in + 4;
    for (uint8_t i = 0U; i < r.count; ++i, p += PLAN_ITEM_LEN) {
        rlp_space_data_t *d = &r.data[i];
        d->subtype = p[0];
        d->has_content = p[1] != 0U;
        d->size = get32(p + 2);
        memcpy(d->label, p + 6, RLP_SPACE_LABEL_MAX);
        if (d->size > space - total) return false;
        total += d->size;
    }
    uint32_t at = space - total;
    r.app_size = at + head_of(&r);
    for (uint8_t i = 0U; i < r.count; ++i) {
        r.data[i].offset = at;
        at += r.data[i].size;
    }
    if (!plan_ok(&r)) return false;
    *plan = r;
    return true;
}
