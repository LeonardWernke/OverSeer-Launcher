#include "system_manager/services.h"

#include <stdbool.h>
#include <stdint.h>
#include "app_manager/app_download.h"
#include "app_manager/app_install.h"
#include "app_manager/app_prefs.h"
#include "app_manager/app_updates.h"
#include "app_manager/parts.h"
#include "configuration_manager/configuration_manager.h"
#include "github_manager/github_manager.h"
#include "network_manager/http_stream.h"
#include "network_manager/network_manager.h"
#include "network_manager/relay.h"
#include "network_manager/vpn.h"
#include "storage_manager/launcher_backup.h"
#include "system_manager/destruct.h"
#include "system_manager/system_manager.h"
#include "web_ui/web_server.h"

void rlp_services_tick(void) {
    static uint8_t s_dl_ticks;
    static bool    s_hs_active;
    static uint32_t s_ticks;

    /* Web access & hotspot lifecycle (pause HTTPS web server during launcher download). */
    rlp_gh_status_t gs;
    rlp_gh_get_status(&gs);
    if (!gs.downloading) s_dl_ticks = 0;
    else if (s_dl_ticks < 4) s_dl_ticks++;

    bool web_en = rlp_cfg_get()->web_ui_enabled != 0 && rlp_sys_get_state() == RLP_SYS_RUNNING;
    bool want_hs = web_en && (rlp_pref_get(RLP_PREF_HOTSPOT) != 0);
    if (want_hs && !s_hs_active) {
        if (rlp_net_hotspot_start() == ESP_OK) s_hs_active = true;
    } else if (!want_hs && s_hs_active) {
        rlp_net_hotspot_stop();
        s_hs_active = false;
    }
    rlp_vpn_tick();

    /* A download needs the memory of the web server. */
    rlp_inst_status_t is;
    rlp_inst_get_status(&is);
    bool want_web = web_en && (s_hs_active || rlp_net_is_connected()) && (s_dl_ticks < 4) &&
                    !(is.busy && is.src == RLP_INST_SRC_URL) && !rlp_dl_needs_web_memory() &&
                    !rlp_http_wants_web_off();
    if (want_web && !rlp_web_is_running()) rlp_web_start();
    else if (!want_web && rlp_web_is_running()) rlp_web_stop();
    rlp_web_relay_door(rlp_relay_is_on());
    rlp_relay_tick();

    if ((++s_ticks & 1U) != 0U) return;
    rlp_destruct_status_t dst;
    rlp_destruct_get(&dst);
    const bool inst_busy = rlp_inst_is_busy();
    rlp_http_stream_watch();
    rlp_dl_tick();
    if (!inst_busy && !rlp_dl_busy() && !gs.downloading && !dst.locked) rlp_parts_tick();
    if (!inst_busy && !rlp_dl_busy() && !rlp_upd_busy() && s_ticks % 20U == 0U) rlp_launcher_bkp_resume();
    if (!inst_busy && !rlp_launcher_bkp_is_restoring() && !gs.downloading && !dst.grace && !dst.locked) rlp_inst_bring_back();
}
