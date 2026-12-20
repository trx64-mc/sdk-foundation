#include "netsvc.h"
#include "libtab.h"
#include "rest.h"
#include "appsvc.h"
#include "network_config.h"
#include "network_interface.h"
#include "syslog.h"
#include "product.h"
#include "itu.h"
#include "u64.h"
#include "versions.h"
#include "trx_io.h"
#include "json.h"
#include "gitinfo.h"
#include "FreeRTOS.h"
#include "task.h"
#include "socket.h"
#include "netdb.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>

Syslog syslog;                                          // the instance syslog.h declares extern
static volatile bool g_syslog_on;

void netsvc_log_char(int c)
{
    if (g_syslog_on) {
        syslog.charout(c);
    }
}

// ---- what REST asks of the store -------------------------------------------------------------------------------------------------------------------------
static const char *rest_password(void)
{
    return networkConfig.cfg->get_string(CFG_NETWORK_PASSWORD);
}
static bool rest_enabled(void)
{
    return networkConfig.cfg->get_value(CFG_NETWORK_HTTP_SERVICE) != 0;
}
static const char *unique_id(void)
{
    const char *u = networkConfig.cfg->get_string(CFG_NETWORK_UNIQUE_ID);
    if (u && !strcmp(u, "Default")) {
        return getProductUniqueId();
    }
    return u;
}

// ---- the identity (T268 B2): one builder for the UDP ident reply (FW socket_dma.cc:531-640) and /v1/info (FW api/routes.cc:199-264) -------------------------
// The members both answers carry, in the order of the reply: `product` (the ident reply's is the versioned string, /v1/info's the bare name), the firmware, FPGA
// and core versions, the host name.
static void ident_common(JSON_Object *obj, bool versioned_product)
{
    char product[64];
    if (versioned_product) {
        getProductVersionString(product, sizeof(product), true);
    } else {
        snprintf(product, sizeof(product), "%s", getProductString());
    }
    char fpga_version[8];
    snprintf(fpga_version, sizeof(fpga_version), "1%02x", getFpgaVersion());
    char core_version[8];
    snprintf(core_version, sizeof(core_version), "1.%02x", C64_CORE_VERSION);
    obj->add("product", product)->add("firmware_version", APPL_VERSION_ASCII)->add("fpga_version", fpga_version)->add("core_version", core_version)
       ->add("hostname", networkConfig.cfg->get_string(CFG_NETWORK_HOSTNAME));
}

// /v1/info's members beyond the base's own (rest.h RestHooks::ident): the common ones, the commit, the first wired and the first wireless interface's MAC (FW
// routes.cc: one of each kind, none for an interface that never learned its address), `trx64` (trx_io_ident, with the runtime port when one is announced).
// The members without the braces, for rest.cc to put beside its own; -1 when they do not fit.
static int rest_ident(char *buf, int cap)
{
    JSON_Object *obj = JSON::Obj();
    ident_common(obj, false);
    obj->add("git_commit_hash", APP_VERSION_HASH);
    static const char *const mac_keys[2] = { "ethernet_mac", "wifi_mac" };
    bool reported[2] = { false, false };
    for (int i = 0; i < NetworkInterface::getNumberOfInterfaces(); i++) {
        NetworkInterface *intf = NetworkInterface::getInterface(i);
        if (!intf) {
            continue;
        }
        const int kind = intf->is_wireless() ? 1 : 0;
        uint8_t mac[6];
        intf->getMacAddr(mac);
        if (reported[kind] || !(mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5])) {
            continue;
        }
        char mac_str[18];
        snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        obj->add(mac_keys[kind], mac_str);
        reported[kind] = true;
    }
    JSON_Object *trx = trx_io_ident();
    if (trx) {
        obj->add("trx64", trx);
    }
    int n = rest_object_members(obj->render(), buf, cap);             // the outer braces only: `trx64`, the last member, keeps its own
    delete obj;
    return n;
}

// ---- Ultimate ident, UDP 64 (FW socket_dma.cc:531-640): the answer to "json..." is a JSON object, any other text is echoed with the host name and the title ------
static void ident_task(void *)
{
    char menu_header[64];
    getProductTitleString(menu_header, sizeof(menu_header), true);
    for (;;) {
        while (!networkConfig.cfg->get_value(CFG_NETWORK_ULTIMATE_IDENT_SERVICE)) {
            vTaskDelay(2000 / portTICK_PERIOD_MS);
        }
        int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
        if (sockfd < 0) {
            vTaskDelay(2000 / portTICK_PERIOD_MS);
            continue;
        }
        struct timeval tv;
        tv.tv_sec = 1;
        tv.tv_usec = 0;
        setsockopt(sockfd, SOL_SOCKET, SO_RCVTIMEO, (char *)&tv, sizeof(tv));
        struct sockaddr_in serv, cli;
        memset(&serv, 0, sizeof(serv));
        serv.sin_family = AF_INET;
        serv.sin_addr.s_addr = INADDR_ANY;
        serv.sin_port = htons(64);
        if (bind(sockfd, (struct sockaddr *)&serv, sizeof(serv)) < 0) {
            lwip_close(sockfd);
            vTaskDelay(5000 / portTICK_PERIOD_MS);
            continue;
        }
        while (networkConfig.cfg->get_value(CFG_NETWORK_ULTIMATE_IDENT_SERVICE)) {
            char msg[256];
            socklen_t cl = sizeof(cli);
            int n = recvfrom(sockfd, msg, sizeof(msg) - 1, 0, (struct sockaddr *)&cli, &cl);
            if (n < 0) {
                if (errno != EAGAIN && errno != EWOULDBLOCK) {
                    vTaskDelay(500);
                }
                continue;
            }
            msg[n] = 0;
            const char *hostname = networkConfig.cfg->get_string(CFG_NETWORK_HOSTNAME);
            if (!strncmp(msg, "json", 4)) {
                if (n > 36) {
                    msg[36] = 0;
                }
                JSON_Object *obj = JSON::Obj();
                ident_common(obj, true);
                obj->add("menu_header", menu_header)->add("your_string", msg + 4);
                if (*networkConfig.cfg->get_string(CFG_NETWORK_PASSWORD)) {
                    obj->add("password_protected", true);                // FW socket_dma.cc:607: the flag only; ident itself is not guarded
                }
                const char *uid = unique_id();
                if (uid && *uid) {
                    obj->add("unique_id", uid);
                }
                JSON_Object *trx = trx_io_ident();
                if (trx) {
                    obj->add("trx64", trx);
                }
                const char *out = obj->render();
                sendto(sockfd, out, strlen(out), 0, (struct sockaddr *)&cli, cl);
                delete obj;
            } else {
                if (n > 32) {
                    n = 32;
                }
                snprintf(msg + n, sizeof(msg) - n, ",%s,%s", hostname, menu_header);
                sendto(sockfd, msg, strlen(msg), 0, (struct sockaddr *)&cli, cl);
            }
        }
        lwip_close(sockfd);
    }
}

// T268 B5: GET /v1/drives reads the drive library's table, when the app is linked with it
static const void *drive_table(uint32_t *size)
{
    return libtab_export("cbm1541", 1, size);
}

void netsvc_apply(CoreCtx *c)
{
    static bool started;
    if (started || !networkConfig.cfg) {
        return;
    }
    started = true;
    RestHooks h;
    h.password = rest_password;
    h.enabled = rest_enabled;
    h.unique_id = unique_id;
    h.ident = rest_ident;
    h.drive_table = drive_table;
    h.rpc_port = appsvc_rpc_port;                                   // T268 B7: apps:run_file and apps/<id>:run say the runtime service runs (423)
    rest_set_hooks(h);
    xTaskCreate(ident_task, "UDP Ident Task", 2 * configMINIMAL_STACK_SIZE, NULL, PRIO_NETSERVICE, NULL);
    libtab_start(c);                                                // what the linked libraries start once the network is set (the Ultimate DMA service, TCP 64: only for a core that has the dma.* operations)
    g_syslog_on = syslog.init(8192);                                // FW syslog.cc:14-55: only with a valid server; the setting is read here, once
}
