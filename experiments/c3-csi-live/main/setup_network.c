/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "setup_network.h"
#include "setup_network_state.h"
#include "dashboard_access.h"
#include "device_identity.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "cJSON.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mbedtls/platform_util.h"

typedef enum { DRIVER_IDLE, DRIVER_STOPPING, DRIVER_STARTING, DRIVER_CONNECTING, DRIVER_READY } driver_phase_t;
static setup_network_state_t state;
static SemaphoreHandle_t mutex;
static nvs_handle_t storage;
static wifi_credentials_t previous;
static bool previous_usable, station_running, associated, driver_configured;
static wifi_direct_mode_t previous_mode, candidate_mode;
static driver_phase_t driver;
static uint32_t driver_revision;
static unsigned reported_revision;
static setup_phase_t reported_phase=SETUP_EXPIRED;
static const char *TAG = "setup_network";
static int64_t now_seconds(void) { return esp_timer_get_time() / 1000000; }
static void random_token(char output[33])
{
    uint8_t bytes[16]; static const char hex[] = "0123456789abcdef";
    esp_fill_random(bytes, sizeof(bytes));
    for (unsigned i = 0; i < 16; ++i) { output[2*i]=hex[bytes[i]>>4]; output[2*i+1]=hex[bytes[i]&15]; }
    output[32]=0; mbedtls_platform_zeroize(bytes,sizeof(bytes));
}
esp_err_t setup_network_init(nvs_handle_t store, const wifi_config_t *saved, bool configured,
                             wifi_direct_mode_t mode)
{
    mutex = xSemaphoreCreateMutex();
    if (!mutex) return ESP_ERR_NO_MEM;
    storage = store;
    previous_mode = mode;
    previous_usable = configured && wifi_credentials_from_config(saved, &previous);
    char cookie[33], csrf[33]; random_token(cookie); random_token(csrf);
    bool ready = (previous_usable || mode != WIFI_DIRECT_OFF) && dashboard_password_set();
    setup_state_init(&state, now_seconds(), !ready, cookie, csrf);
    mbedtls_platform_zeroize(cookie,sizeof(cookie)); mbedtls_platform_zeroize(csrf,sizeof(csrf));
    return ESP_OK;
}
static const uint8_t *ipv4_address(const struct sockaddr_storage *address)
{
    if (address->ss_family == AF_INET) return (const uint8_t *)&((const struct sockaddr_in *)address)->sin_addr;
#if CONFIG_LWIP_IPV6
    if (address->ss_family == AF_INET6) {
        const uint8_t *bytes = (const uint8_t *)&((const struct sockaddr_in6 *)address)->sin6_addr;
        static const uint8_t prefix[] = {0,0,0,0,0,0,0,0,0,0,255,255};
        if (!memcmp(bytes,prefix,sizeof(prefix))) return bytes+12;
    }
#endif
    return NULL;
}
static bool ap_socket(int socket)
{
    struct sockaddr_storage local, peer; socklen_t size=sizeof(local);
    if (getsockname(socket,(struct sockaddr *)&local,&size)) return false;
    size=sizeof(peer);
    if (getpeername(socket,(struct sockaddr *)&peer,&size)) return false;
    const uint8_t *destination=ipv4_address(&local), *source=ipv4_address(&peer);
    return destination && setup_ap_address(destination, 4) && source && setup_ap_client_address(source);
}
esp_err_t setup_network_accept(httpd_handle_t server, int socket)
{
    (void)server; return ap_socket(socket) ? ESP_OK : ESP_FAIL;
}
static void portal_dns_task(void *argument)
{
    int socket_fd = (int)(intptr_t)argument;
    uint8_t packet[512];
    for (;;) {
        struct sockaddr_in client = {0};
        socklen_t client_length = sizeof(client);
        ssize_t length = recvfrom(socket_fd, packet, sizeof(packet), 0,
                                  (struct sockaddr *)&client, &client_length);
        if (length < 0) {
            if (errno == EINTR) continue;
            break;
        }
        const uint8_t *source = (const uint8_t *)&client.sin_addr.s_addr;
        if (client.sin_family != AF_INET || !setup_ap_client_address(source)) continue;
        size_t response = setup_portal_dns_reply(packet, (size_t)length, sizeof(packet));
        if (response) sendto(socket_fd, packet, response, 0, (struct sockaddr *)&client, client_length);
    }
    close(socket_fd);
    ESP_LOGW(TAG, "Setup DNS stopped");
    vTaskDelete(NULL);
}

void setup_network_start_portal(void)
{
    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = inet_addr("192.168.4.1"),
        .sin_port = htons(53),
    };
    int socket_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    struct ifreq interface = {0};
    if (socket_fd >= 0 && ap &&
        esp_netif_get_netif_impl_name(ap, interface.ifr_name) == ESP_OK && interface.ifr_name[0] &&
        setsockopt(socket_fd, SOL_SOCKET, SO_BINDTODEVICE, &interface, sizeof(interface)) == 0 &&
        bind(socket_fd, (struct sockaddr *)&address, sizeof(address)) == 0 &&
        xTaskCreate(portal_dns_task, "setup_dns", 3072, (void *)(intptr_t)socket_fd, 4, NULL) == pdPASS) {
        return;
    }
    if (socket_fd >= 0) close(socket_fd);
    ESP_LOGW(TAG, "Android setup prompt unavailable");
}

esp_err_t setup_network_probe_handler(httpd_req_t *req)
{
    char host[64];
    if (!ap_socket(httpd_req_to_sockfd(req)) ||
        httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK ||
        !setup_portal_probe_host(host)) return httpd_resp_send_404(req);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "Open Mimamori setup");
}

static bool ap_origin(httpd_req_t *req)
{
    char host[88],origin[100]={0};
    size_t size=httpd_req_get_hdr_value_len(req,"Origin");
    if (!ap_socket(httpd_req_to_sockfd(req)) || size>=sizeof(origin)
        || httpd_req_get_hdr_value_str(req,"Host",host,sizeof(host))!=ESP_OK
        || (size && httpd_req_get_hdr_value_str(req,"Origin",origin,sizeof(origin))!=ESP_OK)) return false;
    return device_request_origin(host,origin,NULL,true);
}
static bool access_request(httpd_req_t *req, bool write)
{
    char cookies[192],csrf[33]={0},action[12];
    if (!mutex || !ap_origin(req) || httpd_req_get_hdr_value_str(req,"Cookie",cookies,sizeof(cookies))!=ESP_OK) return false;
    if (write && (httpd_req_get_hdr_value_str(req,"X-CSI-CSRF",csrf,sizeof(csrf))!=ESP_OK
        || httpd_req_get_hdr_value_str(req,"X-CSI-Action",action,sizeof(action))!=ESP_OK || strcmp(action,"setup"))) return false;
    xSemaphoreTake(mutex,portMAX_DELAY);
    bool result=setup_state_session(&state,cookies,csrf,write,now_seconds());
    xSemaphoreGive(mutex); return result;
}
bool setup_network_reader(httpd_req_t *req) { return access_request(req,false); }
bool setup_network_writer(httpd_req_t *req) { return access_request(req,true); }
bool setup_network_bootstrap(httpd_req_t *req, char csrf[33], char cookie[128])
{
    if (!mutex || !ap_origin(req)) return false;
    xSemaphoreTake(mutex,portMAX_DELAY);
    bool valid=setup_state_remaining(&state,now_seconds())!=0;
    if (valid) {
        snprintf(cookie,128,"mimamori_setup=%s; Path=/; Max-Age=1800; HttpOnly; SameSite=Strict",state.cookie);
        memcpy(csrf,state.csrf,33);
    }
    xSemaphoreGive(mutex);
    // ESP-IDF stores the header pointer; the handler owns its buffer until send.
    return valid && httpd_resp_set_hdr(req,"Set-Cookie",cookie)==ESP_OK;
}
void setup_network_activity(void)
{
    xSemaphoreTake(mutex,portMAX_DELAY); setup_state_activity(&state,now_seconds()); xSemaphoreGive(mutex);
}
bool setup_network_registered(void)
{
    xSemaphoreTake(mutex,portMAX_DELAY);
    bool result=previous_usable || previous_mode!=WIFI_DIRECT_OFF;
    xSemaphoreGive(mutex); return result;
}
static esp_err_t error_response(httpd_req_t *req, unsigned status, const char *error)
{
    const char *label=status==400?"400 Bad Request":status==403?"403 Forbidden":status==409?"409 Conflict":"500 Internal Server Error";
    char body[64]; snprintf(body,sizeof(body),"{\"error\":\"%s\"}",error);
    httpd_resp_set_status(req,label); httpd_resp_set_type(req,"application/json");
    httpd_resp_set_hdr(req,"Cache-Control","no-store"); return httpd_resp_sendstr(req,body);
}
static int receive_json(httpd_req_t *req, char body[769])
{
    if (!req->content_len || req->content_len>768) { error_response(req,400,"body"); return -1; }
    size_t received=0;
    while (received<req->content_len) {
        int count=httpd_req_recv(req,body+received,req->content_len-received);
        if (count<=0) { mbedtls_platform_zeroize(body,769); error_response(req,400,"body"); return -1; }
        received+=count;
    }
    body[received]=0; return (int)received;
}
static esp_err_t status_response(httpd_req_t *req)
{
    struct {
        setup_phase_t phase; setup_reason_t reason; uint32_t revision,ip; unsigned remaining;
        wifi_direct_mode_t mode;
        bool using_saved,committed,configured;
        char operation[33],ssid[33],saved_ssid[33];
    } snapshot;
    xSemaphoreTake(mutex,portMAX_DELAY);
    setup_state_tick(&state,now_seconds(),associated);
    snapshot.phase=state.phase; snapshot.reason=state.reason; snapshot.revision=state.revision; snapshot.ip=state.ip;
    snapshot.remaining=setup_state_remaining(&state,now_seconds()); snapshot.using_saved=state.using_saved;
    snapshot.mode=candidate_mode;
    snapshot.committed=state.committed; snapshot.configured=previous_usable;
    memcpy(snapshot.operation,state.operation,33); memcpy(snapshot.ssid,state.candidate.ssid,33); memcpy(snapshot.saved_ssid,previous.ssid,33);
    xSemaphoreGive(mutex);
    char ip_url[48]={0},fingerprint[65]={0},body[1024]; esp_ip4_addr_t ip={.addr=snapshot.ip};
    if (snapshot.committed && snapshot.mode==WIFI_DIRECT_HOST) strcpy(ip_url,"https://" WIFI_DIRECT_GATEWAY "/");
    else if (ip.addr && snapshot.mode==WIFI_DIRECT_SENSOR) strcpy(ip_url,"https://" WIFI_DIRECT_SENSOR_IP "/");
    else if (ip.addr) snprintf(ip_url,sizeof(ip_url),"https://" IPSTR "/",IP2STR(&ip));
    dashboard_fingerprint(fingerprint);
    cJSON *root=cJSON_CreateObject();
    if (!root) return error_response(req,500,"memory");
    cJSON_AddStringToObject(root,"state",setup_phase_name(snapshot.phase));
    cJSON_AddStringToObject(root,"reason",setup_reason_name(snapshot.reason));
    cJSON_AddStringToObject(root,"mode",snapshot.mode==WIFI_DIRECT_HOST?"direct-host":
        snapshot.mode==WIFI_DIRECT_SENSOR?"direct-sensor":"home");
    cJSON_AddStringToObject(root,"operationId",snapshot.operation); cJSON_AddNumberToObject(root,"revision",snapshot.revision);
    cJSON_AddStringToObject(root,"ssid",snapshot.ssid); cJSON_AddStringToObject(root,"savedSsid",snapshot.saved_ssid);
    cJSON_AddBoolToObject(root,"useSaved",snapshot.using_saved); cJSON_AddBoolToObject(root,"saved",snapshot.committed);
    cJSON_AddBoolToObject(root,"networkConfigured",snapshot.configured); cJSON_AddBoolToObject(root,"wifiSaved",snapshot.configured);
    cJSON_AddBoolToObject(root,"passwordConfigured",dashboard_password_set());
    cJSON_AddNumberToObject(root,"remainingSeconds",snapshot.remaining);
    cJSON_AddStringToObject(root,"dashboardUrl",device_url()); cJSON_AddStringToObject(root,"ipUrl",ip_url);
    cJSON_AddStringToObject(root,"tlsSha256",fingerprint);
    bool printed=cJSON_GetArraySize(root)==16 && cJSON_PrintPreallocated(root,body,sizeof(body),false); cJSON_Delete(root);
    if (!printed) return error_response(req,500,"memory");
    httpd_resp_set_type(req,"application/json"); httpd_resp_set_hdr(req,"Cache-Control","no-store");
    return httpd_resp_sendstr(req,body);
}
esp_err_t setup_network_handler(httpd_req_t *req)
{
    if (!(req->method==HTTP_POST?setup_network_writer(req):setup_network_reader(req))) return error_response(req,403,"access");
    if (req->method!=HTTP_POST) return status_response(req);
    if (!dashboard_password_set()) return error_response(req,409,"password_required");
    char body[769],operation[33]; wifi_credentials_t value; bool saved,direct;
    int length=receive_json(req,body);
    if (length<0) return ESP_FAIL;
    esp_err_t error=setup_parse_start(body,length,&value,&saved,&direct);
    mbedtls_platform_zeroize(body,sizeof(body));
    if (error!=ESP_OK) return error_response(req,400,"credentials");
    random_token(operation);
    xSemaphoreTake(mutex,portMAX_DELAY);
    if (saved && !previous_usable) error=ESP_ERR_NOT_FOUND;
    else {
        if (saved) value=previous;
        error=setup_state_start(&state,&value,saved,operation,now_seconds());
        if (error==ESP_OK) candidate_mode=direct?WIFI_DIRECT_SENSOR:WIFI_DIRECT_OFF;
    }
    xSemaphoreGive(mutex);
    mbedtls_platform_zeroize(&value,sizeof(value));
    if (error!=ESP_OK) return error_response(req,409,error==ESP_ERR_NOT_FOUND?"no_saved":"state");
    httpd_resp_set_status(req,"202 Accepted"); return status_response(req);
}

esp_err_t setup_direct_credentials(wifi_credentials_t *value)
{
    memset(value,0,sizeof(*value));
    snprintf(value->ssid,sizeof(value->ssid),WIFI_DIRECT_SSID_PREFIX "%s",device_id()+6);
    return dashboard_direct_password(value->password);
}

esp_err_t setup_direct_handler(httpd_req_t *req)
{
    if (req->method==HTTP_GET) {
        if (!setup_network_reader(req)) return error_response(req,403,"access");
        wifi_credentials_t value;
        if (setup_direct_credentials(&value)!=ESP_OK) return error_response(req,500,"credentials");
        char fingerprint[65]={0},body[320];
        dashboard_fingerprint(fingerprint);
        snprintf(body,sizeof(body),"{\"ssid\":\"%s\",\"password\":\"%s\",\"dashboardUrl\":\"%s\","
                 "\"ipUrl\":\"https://" WIFI_DIRECT_GATEWAY "/\",\"tlsSha256\":\"%s\"}",
                 value.ssid,value.password,device_url(),fingerprint);
        mbedtls_platform_zeroize(&value,sizeof(value));
        httpd_resp_set_type(req,"application/json"); httpd_resp_set_hdr(req,"Cache-Control","no-store");
        esp_err_t result=httpd_resp_sendstr(req,body);
        mbedtls_platform_zeroize(body,sizeof(body));
        return result;
    }
    if (!setup_network_writer(req)) return error_response(req,403,"access");
    if (req->content_len) return error_response(req,400,"body");
    if (!dashboard_password_set()) return error_response(req,409,"password_required");
    esp_err_t error=ESP_ERR_INVALID_STATE;
    xSemaphoreTake(mutex,portMAX_DELAY);
    int64_t now=now_seconds();
    if (state.committed && candidate_mode==WIFI_DIRECT_HOST) error=ESP_OK;
    else if (!state.committed && state.phase!=SETUP_CONNECTING && setup_state_remaining(&state,now)>=SETUP_HANDOFF_SECONDS) {
        error=wifi_direct_save(storage,WIFI_DIRECT_HOST,NULL);
        if (error==ESP_OK) {
            previous_mode=candidate_mode=WIFI_DIRECT_HOST;
            state.phase=SETUP_READY; state.operation[0]=0;
            setup_state_committed(&state,now);
        }
    }
    xSemaphoreGive(mutex);
    if (error!=ESP_OK) return error_response(req,error==ESP_ERR_INVALID_STATE?409:500,"save");
    return status_response(req);
}
esp_err_t setup_network_cancel_handler(httpd_req_t *req)
{
    if (!setup_network_writer(req)) return error_response(req,403,"access");
    char body[769],operation[33]; uint32_t revision;
    int length=receive_json(req,body); if (length<0) return ESP_FAIL;
    esp_err_t error=setup_parse_operation(body,length,operation,&revision,false); mbedtls_platform_zeroize(body,sizeof(body));
    if (error!=ESP_OK) return error_response(req,400,"body");
    xSemaphoreTake(mutex,portMAX_DELAY);
    error=setup_state_cancel(&state,operation,now_seconds()); xSemaphoreGive(mutex);
    return error==ESP_OK?status_response(req):error_response(req,409,"state");
}
static bool same_station(const wifi_credentials_t *value, uint32_t ip)
{
    wifi_ap_record_t ap; esp_netif_ip_info_t current;
    esp_netif_t *station=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    return station && esp_wifi_sta_get_ap_info(&ap)==ESP_OK && esp_netif_get_ip_info(station,&current)==ESP_OK
        && current.ip.addr==ip && strnlen((const char *)ap.ssid,sizeof(ap.ssid))==strlen(value->ssid)
        && !memcmp(ap.ssid,value->ssid,strlen(value->ssid));
}
esp_err_t setup_network_finish_handler(httpd_req_t *req)
{
    if (!setup_network_writer(req) || !dashboard_password_set()) return error_response(req,403,"access");
    char body[769],operation[33]; uint32_t revision;
    int length=receive_json(req,body); if (length<0) return ESP_FAIL;
    esp_err_t error=setup_parse_operation(body,length,operation,&revision,true); mbedtls_platform_zeroize(body,sizeof(body));
    if (error!=ESP_OK) return error_response(req,400,"body");
    xSemaphoreTake(mutex,portMAX_DELAY);
    setup_state_tick(&state,now_seconds(),associated);
    if (!setup_state_finish(&state,operation,revision,now_seconds())) error=ESP_ERR_INVALID_STATE;
    else if (!state.committed) {
        if (!same_station(&state.candidate,state.ip)) {
            setup_state_failed(&state,state.revision,SETUP_REASON_CONNECTION); error=ESP_ERR_INVALID_STATE;
        } else {
            if (candidate_mode==WIFI_DIRECT_SENSOR)
                error=wifi_direct_save(storage,WIFI_DIRECT_SENSOR,&state.candidate);
            else {
                error=wifi_settings_save(storage,&state.candidate);
                if (error==ESP_OK && previous_mode!=WIFI_DIRECT_OFF)
                    error=wifi_direct_save(storage,WIFI_DIRECT_OFF,NULL);
            }
            if (error==ESP_OK) {
                if (candidate_mode==WIFI_DIRECT_OFF) {
                    previous=state.candidate; previous_usable=true;
                }
                previous_mode=candidate_mode;
                setup_state_committed(&state,now_seconds());
                ESP_LOGI(TAG,"Wi-Fi settings saved after successful connection test");
            }
        }
    }
    xSemaphoreGive(mutex);
    if (error!=ESP_OK) return error_response(req,error==ESP_ERR_INVALID_STATE?409:500,error==ESP_ERR_INVALID_STATE?"state":"save");
    return status_response(req);
}
static setup_reason_t disconnect_reason(unsigned reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_FAIL: case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: case WIFI_REASON_HANDSHAKE_TIMEOUT:
        return SETUP_REASON_AUTH;
    case WIFI_REASON_NO_AP_FOUND: case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD: case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        return SETUP_REASON_NOT_FOUND;
    default: return SETUP_REASON_CONNECTION;
    }
}
void setup_network_event(esp_event_base_t base, int32_t id, void *data)
{
    if (!mutex) return;
    if (base==WIFI_EVENT && id==WIFI_EVENT_AP_STACONNECTED) {
        ESP_LOGI(TAG,"Setup Wi-Fi client connected"); return;
    }
    if (base==IP_EVENT && id==IP_EVENT_AP_STAIPASSIGNED) {
        ESP_LOGI(TAG,"Setup Wi-Fi address assigned"); return;
    }
    xSemaphoreTake(mutex,portMAX_DELAY);
    setup_state_tick(&state,now_seconds(),associated);
    if (base==WIFI_EVENT) {
        if (id==WIFI_EVENT_STA_START) station_running=true;
        else if (id==WIFI_EVENT_STA_STOP) { station_running=false; associated=false; }
        else if (id==WIFI_EVENT_STA_CONNECTED && driver==DRIVER_CONNECTING) associated=true;
        else if (id==WIFI_EVENT_STA_DISCONNECTED) {
            associated=false;
            if (driver==DRIVER_CONNECTING || driver==DRIVER_READY)
                setup_state_failed(&state,driver_revision,disconnect_reason(((wifi_event_sta_disconnected_t *)data)->reason));
        }
    } else if (base==IP_EVENT && id==IP_EVENT_STA_GOT_IP &&
               (driver==DRIVER_CONNECTING || driver==DRIVER_READY) && state.revision==driver_revision
               && (state.phase==SETUP_CONNECTING || state.phase==SETUP_READY) && !state.committed) {
        const ip_event_got_ip_t *event=data;
        if (same_station(&state.candidate,event->ip_info.ip.addr)) {
            uint32_t mask=inet_addr("255.255.255.0"),ap=inet_addr("192.168.4.1");
            if ((event->ip_info.ip.addr&mask)==(ap&mask) || (event->ip_info.gw.addr&mask)==(ap&mask))
                setup_state_failed(&state,driver_revision,SETUP_REASON_ADDRESS);
            else if (candidate_mode==WIFI_DIRECT_SENSOR && event->ip_info.gw.addr!=inet_addr(WIFI_DIRECT_GATEWAY))
                setup_state_failed(&state,driver_revision,SETUP_REASON_DIRECT);
            else { setup_state_ready(&state,driver_revision,event->ip_info.ip.addr); if(state.phase==SETUP_READY)driver=DRIVER_READY; }
        }
    } else if (base==IP_EVENT && id==IP_EVENT_STA_LOST_IP && driver==DRIVER_READY) {
        esp_netif_ip_info_t info; esp_netif_t *station=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (!station || esp_netif_get_ip_info(station,&info)!=ESP_OK || !info.ip.addr)
            setup_state_failed(&state,driver_revision,SETUP_REASON_DHCP);
    }
    xSemaphoreGive(mutex);
}
static esp_err_t stop_station(void)
{
    wifi_mode_t mode;
    if (esp_wifi_get_mode(&mode)==ESP_OK && (mode==WIFI_MODE_STA || mode==WIFI_MODE_APSTA)) {
        wifi_config_t empty={0}; esp_wifi_disconnect(); esp_wifi_set_config(WIFI_IF_STA,&empty);
    }
    return esp_wifi_set_mode(WIFI_MODE_AP);
}
setup_exit_t setup_network_tick(void)
{
    enum { NOTHING, STOP, ENABLE, CONNECT } action=NOTHING;
    wifi_credentials_t value={0}; uint32_t revision;
    xSemaphoreTake(mutex,portMAX_DELAY);
    int64_t now=now_seconds(); setup_state_tick(&state,now,associated);
    if (state.revision!=reported_revision || state.phase!=reported_phase) {
        reported_revision=state.revision;reported_phase=state.phase;
        ESP_LOGI(TAG,"Connection check: %s; reason: %s",setup_phase_name(state.phase),setup_reason_name(state.reason));
        if(state.phase==SETUP_READY && state.ip) {
            esp_ip4_addr_t ip={.addr=state.ip};
            ESP_LOGI(TAG,"Dashboard after setup: https://" IPSTR "/",IP2STR(&ip));
        }
    }
    if ((state.committed && now>=state.switch_after) || state.phase==SETUP_EXPIRED) {
        bool ready=(previous_usable || previous_mode!=WIFI_DIRECT_OFF) && dashboard_password_set();
        setup_exit_t result=ready?SETUP_RETURN_TO_MEASUREMENT:SETUP_WAIT_FOR_BUTTON;
        setup_state_clear(&state); mbedtls_platform_zeroize(&previous,sizeof(previous));
        xSemaphoreGive(mutex); return result;
    }
    if (state.start_pending) {
        state.start_pending=false; state.stop_pending=false; driver=DRIVER_STOPPING;
        driver_revision=state.revision; driver_configured=false; action=STOP;
    } else if (state.stop_pending) {
        state.stop_pending=false; driver=DRIVER_IDLE; action=STOP;
    } else if (state.phase==SETUP_CONNECTING && state.revision==driver_revision) {
        if (driver==DRIVER_STOPPING && !station_running) { driver=DRIVER_STARTING; value=state.candidate; action=ENABLE; }
        else if (driver==DRIVER_STARTING && station_running && driver_configured) { driver=DRIVER_CONNECTING; action=CONNECT; }
    }
    revision=driver_revision; xSemaphoreGive(mutex);
    esp_err_t error=ESP_OK;
    if (action==STOP) error=stop_station();
    else if (action==ENABLE) {
        wifi_config_t config={0}; error=wifi_credentials_config(&value,&config);
        if (error==ESP_OK) error=esp_wifi_set_mode(WIFI_MODE_APSTA);
        if (error==ESP_OK) error=esp_wifi_set_config(WIFI_IF_STA,&config);
        mbedtls_platform_zeroize(&config,sizeof(config));
        xSemaphoreTake(mutex,portMAX_DELAY);
        if (state.revision==revision && state.phase==SETUP_CONNECTING) driver_configured=error==ESP_OK;
        xSemaphoreGive(mutex);
    } else if (action==CONNECT) error=esp_wifi_connect();
    mbedtls_platform_zeroize(&value,sizeof(value));
    if (error!=ESP_OK) {
        xSemaphoreTake(mutex,portMAX_DELAY); setup_state_failed(&state,revision,SETUP_REASON_CONNECTION); xSemaphoreGive(mutex);
        ESP_LOGW(TAG,"Connection test driver operation failed: %s",esp_err_to_name(error));
    }
    return SETUP_STAY;
}
