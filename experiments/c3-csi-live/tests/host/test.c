#include "mock.h"
#include "sdkconfig.h"
#include "telegram_api.h"
#include "debug_log.h"
#include "telegram_settings.h"
#include "notification_monitor.h"
#include "threshold_settings.h"
#include "telegram_remote.h"
#include "telegram_display.h"
#include "recovery.h"
#include "measurement_fixture.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static esp_err_t notification_travel_save(uint32_t until, bool announce)
{
    notification_snapshot_t snapshot;
    uint32_t previous;
    bool enabled;
    notification_plan_get(&snapshot, &previous, &enabled);
    return notification_travel_update(until, announce, snapshot.revision);
}

static void notification_monitor_tick(int64_t second, bool connected, notification_signal_t walk,
                                      notification_signal_t breath, notification_signal_t motion)
{
    measurement_snapshot_t sample = {.second=second, .link.connected=connected, .ready=true, .valid=true,
        .signals={.walk=walk, .breath=breath, .motion=motion}};
    notification_monitor_sample(&sample, true);
}

typedef struct {
    const char *method, *body, *expected_field;
    int http;
} fixture_t;
static fixture_t fixtures[768];
static unsigned read_index, write_index;
static char *last_message;
static char *last_commands;
static unsigned message_id=100;
static bool vary_random;
static unsigned random_serial;
static unsigned char remote_saved[128], remote_staged[128];
static size_t remote_size;
static bool remote_pending, remote_present;
static uint8_t brief_stored, brief_staged;
static bool brief_present, brief_pending, brief_set_fail;
static unsigned brief_writes;
static uint8_t language_stored, language_staged;
static bool language_present, language_pending;
static unsigned language_writes;
static thresholds_t stored_limits, staged_limits; static bool limits_present, limits_pending;
static unsigned legacy_limits[2]; static bool legacy_limits_present;
static unsigned char legacy_config[16]; static bool legacy_config_present;
static unsigned char audit_blob[512]; static size_t audit_size; static bool audit_present, audit_fail;
static notification_config_t staged_config; static bool config_pending;

static esp_http_client_config_t client;
static char mock_path[256];
static const char *mock_post_field;
static bool mock_content_type;
static telegram_destination_t stored, staged;
static bool storage_ready, fail_commit, synchronized = true;
static void (*clock_callback)(struct timeval *);
static unsigned clock_starts;
static bool clock_start_error;
static bool locks[16];
static int mutex_count;
static void (*task)(void *);
static int64_t now = 100;
static time_t synced_time = 1800000000;
static notification_config_t saved_config;
static bool rule_saved;
static notification_plan_t staged_plan, saved_plan, old_plan;
static bool plan_pending, plan_present;
static uint32_t travel_stored[2], travel_staged[2];
static bool travel_saved, travel_pending;
static const char token[] = "1234:fixture_TOKEN_for_local_tests";
static const char nonce[] = "09090909090909090909090909090909";
static telegram_measurement_t current_measurement;

bool telegram_device_status(telegram_language_t language, char *body, size_t size)
{
    return telegram_measurement_text(language, &current_measurement, body, size);
}

static void fixture(const char *method, const char *body, const char *expected_field, int http)
{
    assert(write_index < sizeof(fixtures)/sizeof(fixtures[0]));
    fixtures[write_index++] = (fixture_t){method, body, expected_field, http};
}
static void flush(void)
{
    assert(task);
    void (*run)(void *) = task;
    task = NULL;
    run(NULL);
    assert(read_index == write_index);
}
static unsigned http_clients, http_cleaned, http_performed;
static int http_status;
static bool http_fail_next, http_url_fail_next;
static unsigned header_waits;
static bool awaiting_header;
static void (*during_wait)(void);
static void (*after_headers)(void);
static esp_log_level_t http_level = ESP_LOG_INFO;
esp_log_level_t esp_log_level_get(const char *tag) { assert(!strcmp(tag,"HTTP_CLIENT")); return http_level; }
void esp_log_level_set(const char *tag, esp_log_level_t level) { assert(!strcmp(tag,"HTTP_CLIENT")); http_level = level; }
int esp_http_client_set_timeout_ms(esp_http_client_handle_t c, int ms) { c->timeout_ms = ms; return ESP_OK; }

// The Telegram worker may reuse one client for several fixtures. The mock
// therefore advances the fixture cursor when a request is performed, not when
// a client is created or destroyed, and records how many clients were created.
static void expect_next(const char *path)
{
    assert(read_index < write_index);
    const char *method = strrchr(path, '/');
    if (!(method && !strcmp(method + 1, fixtures[read_index].method))) {
        fprintf(stderr, "FIXTURE MISMATCH: requested %s, next fixture %s (index %u/%u\n",
                method ? method + 1 : "(none)", fixtures[read_index].method, read_index, write_index);
        assert(0);
    }
    assert(!strncmp(path, "/bot", 4));  // layout only: token changes are covered by the reuse test
}
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config)
{
    assert(!strcmp(config->host, "api.telegram.org"));
    assert(config->transport_type == HTTP_TRANSPORT_OVER_SSL);
    assert(config->crt_bundle_attach == esp_crt_bundle_attach);
    assert(config->disable_auto_redirect);
    assert(config->method == HTTP_METHOD_POST);
    expect_next(config->path);
    client = *config;
    mock_content_type = false;
    snprintf(mock_path, sizeof(mock_path), "%s", config->path);
    client.path = mock_path;
    ++http_clients;
    return &client;
}
int esp_http_client_set_url(esp_http_client_handle_t c, const char *url)
{
    assert(c == &client);
    assert(!strncmp(url, "https://api.telegram.org/bot", 28));
    if (http_url_fail_next) { http_url_fail_next = false; return ESP_FAIL; }
    expect_next(url + 24);
    snprintf(mock_path, sizeof(mock_path), "%s", url + 24);
    return ESP_OK;
}
int esp_http_client_set_user_data(esp_http_client_handle_t c, void *data)
{
    assert(c == &client);
    client.user_data = data;
    return ESP_OK;
}
int esp_http_client_set_header(esp_http_client_handle_t c, const char *name, const char *value)
{
    (void)c;
    assert(!strcmp(name, "Content-Type"));
    if (!value) {
        if (!mock_content_type) return ESP_ERR_NOT_FOUND;
        mock_content_type = false;
        return ESP_OK;
    }
    assert(!strcmp(value, strstr(c->path, "/sendDocument")
        ? "multipart/form-data; boundary=----mamorimi-debug-csv" : "application/json"));
    mock_content_type = true;
    return ESP_OK;
}
int esp_http_client_set_post_field(esp_http_client_handle_t c, const char *body, size_t length)
{
    // IDF 5.5.7 deletes Content-Type on NULL and keeps it on an empty body.
    mock_post_field = body;
    if (!body) return esp_http_client_set_header(c, "Content-Type", NULL);
    if (!length) { assert(!body[0]); return ESP_OK; }
    assert(strlen(body) == length);
    if (strstr(c->path, "/sendMessage")) { free(last_message); last_message=strdup(body); }
    if (strstr(c->path, "/setMyCommands")) { free(last_commands); last_commands=strdup(body); }
    const char *needle = fixtures[read_index].expected_field;
    if (needle) assert(strstr(body, needle));
    return ESP_OK;
}
int esp_http_client_perform(esp_http_client_handle_t c)
{
    assert(c == &client);
    if (!awaiting_header) {
        assert(c->timeout_ms == 6000);
        ++http_performed;
        esp_http_client_event_t sent = {.event_id=HTTP_EVENT_HEADERS_SENT, .user_data=c->user_data, .client=c};
        c->event_handler(&sent);
        if (strstr(c->path,"/getUpdates") && strstr(mock_post_field,"callback_query")) {
            assert(strstr(mock_post_field,"\"timeout\":10,") && c->timeout_ms == 250);
        } else {
            assert(c->timeout_ms == 6000);
        }
    }
    if (http_fail_next) { http_fail_next = false; ++read_index; return ESP_FAIL; }
    if (header_waits) {
        assert(c->timeout_ms == 250 && http_level == ESP_LOG_ERROR);
        awaiting_header = true;
        now += c->timeout_ms * 1000;
        if (!--header_waits && during_wait) {
            during_wait();
            during_wait = NULL;
        }
        return ESP_ERR_HTTP_EAGAIN;
    }
    awaiting_header = false;
    esp_http_client_event_t header = {.event_id=HTTP_EVENT_ON_HEADER, .user_data=c->user_data, .client=c};
    c->event_handler(&header);
    assert(c->timeout_ms == 6000);
    if (after_headers) {
        after_headers();
        after_headers = NULL;
    }
    const char *data = fixtures[read_index].body;
    for (size_t offset=0; offset<strlen(data); offset+=7) {
        size_t length=strlen(data)-offset; if(length>7) length=7;
        esp_http_client_event_t event = {HTTP_EVENT_ON_DATA, c->user_data, (char *)data+offset, (int)length, c};
        assert(c->event_handler(&event) == ESP_OK);
    }
    http_status = fixtures[read_index].http;
    ++read_index;
    return ESP_OK;
}
int esp_http_client_get_status_code(esp_http_client_handle_t c) { assert(c == &client); return http_status; }
static debug_log_t *test_log;
uint64_t device_debug_grant(uint32_t revision)
{
    return debug_log_grant(test_log, revision);
}
bool device_debug_snapshot(debug_export_t *view, const debug_telegram_request_t *request)
{
    assert(request);
    return debug_log_allowed(test_log, request) && debug_log_snapshot(test_log, view);
}
bool device_debug_read(const debug_export_t *view, int64_t minute, debug_minute_t *row,
                       const debug_telegram_request_t *request)
{
    assert(request);
    return debug_log_allowed(test_log, request) && debug_log_read(test_log, view, minute, row);
}

static char upload[300000];
static int upload_length, uploaded;
static bool fail_write, revoke_on_write;
static const char *pending_body;
int esp_http_client_open(esp_http_client_handle_t c, int length)
{
    assert(c == &client && strstr(c->path, "/sendDocument"));
    assert(length > 0 && length < (int)sizeof(upload));
    upload_length = length;
    uploaded = 0;
    ++read_index;
    return ESP_OK;
}
int esp_http_client_write(esp_http_client_handle_t c, const char *data, int size)
{
    assert(c == &client && size > 0 && uploaded + size <= upload_length && size <= 896);
    if (uploaded > 1024) {
        if (fail_write) return -1;
        if (revoke_on_write) assert(debug_log_share(test_log, 42, 0, 0));
    }
    if (size > 73) size = 73; // force partial writes
    memcpy(upload + uploaded, data, size);
    uploaded += size;
    upload[uploaded] = 0;
    return size;
}
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t c)
{
    assert(c == &client && uploaded == upload_length);
    http_status = fixtures[read_index-1].http;
    pending_body = fixtures[read_index-1].body;
    return strlen(pending_body);
}
int esp_http_client_read(esp_http_client_handle_t c, char *data, int size)
{
    assert(c == &client && size > 0 && pending_body);
    int n = strlen(pending_body);
    if (!n) { pending_body = NULL; return 0; } // last chunk has no body
    if (n > 7) n = 7;
    assert(size >= n);
    memcpy(data, pending_body, n);
    esp_http_client_event_t event = {HTTP_EVENT_ON_DATA, c->user_data, data, n, c};
    assert(c->event_handler(&event) == ESP_OK);
    pending_body += n;
    return n;
}
static bool http_truncated;
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t c) { assert(c == &client); return !http_truncated && !pending_body; }
int esp_http_client_close(esp_http_client_handle_t c) {
    assert(c == &client);
    pending_body = NULL;
    if (awaiting_header) {
        ++read_index;
        awaiting_header = false;
    }
    return ESP_OK;
}
int esp_http_client_cleanup(esp_http_client_handle_t c) { assert(c == &client); ++http_cleaned; return ESP_OK; }
int esp_crt_bundle_attach(void *unused) { (void)unused; return ESP_OK; }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return ++mutex_count; }
void xSemaphoreTake(SemaphoreHandle_t m, int ticks) { (void)ticks; assert(m && !locks[m]); locks[m] = true; }
void xSemaphoreGive(SemaphoreHandle_t m) { assert(m && locks[m]); locks[m] = false; }
int xTaskCreate(void (*fn)(void *), const char *name, unsigned stack, void *a, int prio, void *handle)
{
    (void)name; (void)stack; (void)a; (void)prio; (void)handle;
    assert(!task);
    task = fn;
    return pdPASS;
}
void vTaskDelete(void *a) { (void)a; }
void esp_fill_random(void *out, size_t len) { memset(out, vary_random ? ++random_serial : 9, len); }
int64_t esp_timer_get_time(void) { return now; }
time_t __wrap_time(time_t *p) { time_t t = synchronized ? synced_time : 0; if (p) *p = t; return t; }
int nvs_get_blob(nvs_handle_t h, const char *key, void *ptr, size_t *len)
{
    (void)h;
    if (!strcmp(key,"notify_cfg3")) {
        if (!old_plan.version) return ESP_ERR_NVS_NOT_FOUND;
        assert(*len==34); memcpy(ptr,&old_plan,*len); return ESP_OK;
    }
    if (!strcmp(key,"notify_cfg4")) {
        if (!plan_present) return ESP_ERR_NVS_NOT_FOUND;
        assert(*len==sizeof(saved_plan)); memcpy(ptr,&saved_plan,*len); return ESP_OK;
    }
    if (!strcmp(key,"notify_cfg1")) {
        if (!legacy_config_present) return ESP_FAIL;
        assert(*len==16); memcpy(ptr,legacy_config,16);return ESP_OK;
    }
    if (!strcmp(key,"thresholds")) {
        if (!legacy_limits_present) return ESP_FAIL;
        assert(*len==sizeof(legacy_limits));memcpy(ptr,legacy_limits,*len);return ESP_OK;
    }
    if (!strcmp(key, "notify_cfg2")) {
        if (!rule_saved) return ESP_FAIL;
        assert(*len == sizeof(saved_config));
        memcpy(ptr, &saved_config, *len);
        return ESP_OK;
    }
    if (!strcmp(key, "travel_mode1")) {
        if (!travel_saved) return ESP_FAIL;
        assert(*len == sizeof(travel_stored));
        memcpy(ptr, travel_stored, *len);
        return ESP_OK;
    }
    if (!strcmp(key, "tg_remote1")) {
        if (!remote_present) return ESP_FAIL;
        assert(*len >= remote_size); memcpy(ptr,remote_saved,remote_size); *len=remote_size; return ESP_OK;
    }
    if (!strcmp(key, "tg_language1")) {
        if (!language_present) return ESP_FAIL;
        assert(*len == 1);
        *(uint8_t *)ptr = language_stored;
        return ESP_OK;
    }
    if (!strcmp(key, "tg_brief1")) {
        if (!brief_present) return ESP_FAIL;
        assert(*len==1);*(uint8_t *)ptr=brief_stored;*len=1;return ESP_OK;
    }
    if (!strcmp(key,"thresholds_v2")) {
        if(!limits_present) return ESP_FAIL;
        assert(*len==sizeof(stored_limits));memcpy(ptr,&stored_limits,*len);return ESP_OK;
    }
    if (!strcmp(key, "audit_chg1")) {
        if (!audit_present) return ESP_FAIL;
        assert(*len >= audit_size); memcpy(ptr, audit_blob, audit_size); *len = audit_size; return ESP_OK;
    }
    assert(!strcmp(key, "telegram_v1"));
    if (!storage_ready) return ESP_FAIL;
    assert(*len == sizeof(stored));
    memcpy(ptr, &stored, *len);
    return ESP_OK;
}
int nvs_set_blob(nvs_handle_t h, const char *key, const void *ptr, size_t len)
{
    (void)h;
    if (!strcmp(key, "audit_chg1")) {
        if (audit_fail) return ESP_FAIL;
        assert(len <= sizeof(audit_blob));
        memcpy(audit_blob, ptr, len);
        audit_size = len;
        audit_present = true;
        return ESP_OK;
    }
    if (!strcmp(key, "notify_cfg4")) {
        assert(len==sizeof(staged_plan)); memcpy(&staged_plan,ptr,len); plan_pending=true; return ESP_OK;
    }
    if (!strcmp(key, "notify_cfg2")) {
        assert(len == sizeof(saved_config));
        memcpy(&staged_config, ptr, len);
        config_pending = true;
        return ESP_OK;
    }
    if (!strcmp(key, "travel_mode1")) {
        assert(len == sizeof(travel_staged));
        memcpy(travel_staged, ptr, len);
        travel_pending = true;
        return ESP_OK;
    }
    if (!strcmp(key,"tg_remote1")) {
        assert(len<=sizeof(remote_staged));memcpy(remote_staged,ptr,len);remote_size=len;remote_pending=true;return ESP_OK;
    }
    if (!strcmp(key, "tg_language1")) {
        assert(len == 1);
        ++language_writes;
        language_staged = *(const uint8_t *)ptr;
        language_pending = true;
        return ESP_OK;
    }
    if (!strcmp(key,"tg_brief1")) {
        assert(len==1);++brief_writes;
        if (brief_set_fail) return ESP_FAIL;
        brief_staged=*(const uint8_t *)ptr;brief_pending=true;return ESP_OK;
    }
    if (!strcmp(key,"thresholds_v2")) { assert(len==sizeof(stored_limits));memcpy(&staged_limits,ptr,len);limits_pending=true;return ESP_OK; }
    assert(!strcmp(key, "telegram_v1") && len == sizeof(staged));
    memcpy(&staged, ptr, len);
    return ESP_OK;
}
int nvs_commit(nvs_handle_t h)
{
    (void)h;
    if (fail_commit) {plan_pending=config_pending=limits_pending=false;return ESP_FAIL;}
    if (plan_pending) {saved_plan=staged_plan;plan_present=true;plan_pending=false;}
    if (config_pending) {saved_config=staged_config;rule_saved=true;config_pending=false;}
    if (limits_pending) {stored_limits=staged_limits;limits_present=true;limits_pending=false;}
    if (travel_pending) {
        memcpy(travel_stored, travel_staged, sizeof(travel_stored));
        travel_saved = true;
        travel_pending = false;
    }
    if(remote_pending) {memcpy(remote_saved,remote_staged,remote_size);remote_pending=false;remote_present=true;}
    if(brief_pending) {brief_stored=brief_staged;brief_present=true;brief_pending=false;}
    if (language_pending) {
        language_stored = language_staged;
        language_present = true;
        language_pending = false;
    }
    stored = staged;
    storage_ready = true;
    return ESP_OK;
}
int esp_netif_sntp_init(esp_sntp_config_t *config) { assert(config->sync_cb && !config->start); clock_callback = config->sync_cb; clock_starts = 0; return ESP_OK; }
int esp_netif_sntp_start(void) { ++clock_starts; return clock_start_error ? ESP_FAIL : ESP_OK; }
int esp_netif_sntp_sync_wait(int t) { (void)t; return ESP_FAIL; }

static void check(const char *expected)
{
    char status[768];
    telegram_settings_status(status, sizeof(status));
    if (!strstr(status, expected)) fprintf(stderr, "STATUS=%s\nEXPECTED=%s\n", status, expected);
    assert(strstr(status, expected));
    assert(!strstr(status, token));
}

static void verified_bot(const char *hook)
{
    fixture("getMe", "{\"ok\":true,\"result\":{\"is_bot\":true,\"username\":\"MimamoriTestBot\"}}", NULL, 200);
    fixture("getWebhookInfo", hook, NULL, 200);
}


int mbedtls_sha256(const unsigned char *input,size_t size,unsigned char *output,int mode) {
    (void)mode; unsigned hash=2166136261u;for(size_t i=0;i<size;i++) hash=(hash^input[i])*16777619u;
    for(unsigned i=0;i<32;i++) output[i]=(hash>>((i%4)*8)) &255;
    return 0;
}
size_t strlcat(char *dst,const char *src,size_t limit) {
    size_t n=strnlen(dst,limit),length=strlen(src);
    if(n<limit) snprintf(dst+n,limit-n,"%s",src);
    return n+length;
}
static void send_fixture(void) {
    char *json=malloc(100);assert(json);
    snprintf(json,100,"{\"ok\":true,\"result\":{\"message_id\":%u}}",++message_id);
    fixture("sendMessage",json,NULL,200);
}

static uint32_t priority_ticket;
static void queue_during_poll(void)
{
    uint32_t revision = telegram_destination_revision();
    assert(telegram_send_notification(revision+1,"wrong recipient")==ESP_ERR_NOT_FOUND);
    assert(!telegram_poll_interrupted());
    assert(telegram_send_tracked_notification(revision,"priority notification",&priority_ticket)==ESP_OK);
    assert(telegram_notification_receipt(priority_ticket).state==TG_RECEIPT_PENDING);
    assert(telegram_send_notification(revision,"must not replace")==ESP_ERR_INVALID_STATE);
    assert(telegram_settings_command("test")==ESP_ERR_INVALID_STATE);
    assert(telegram_poll_interrupted() && !task);
    check("\"busy\":true");
}

static void interrupt_poll(const char *offset)
{
    now+=2000000;
    fixture("getUpdates","",offset,200);
    send_fixture();
    unsigned before=http_performed, clients=http_clients;
    telegram_reuse_end_cycle();
    header_waits=24;
    during_wait=queue_during_poll;
    telegram_settings_tick(now/1000000,true);
    flush();
    assert(!during_wait && !header_waits && !telegram_poll_interrupted() && !task);
    assert(http_level==ESP_LOG_INFO && http_performed==before+2 && http_clients==clients+2);
    assert(http_cleaned==http_clients && strstr(last_message,"priority notification"));
    assert(telegram_notification_receipt(priority_ticket).state==TG_RECEIPT_ACCEPTED);
    check("\"busy\":false");
}

static void commands_fixture(void) {
    fixture("setMyCommands","{\"ok\":true,\"result\":true}","\"scope\":{\"type\":\"chat\"",200);
}

static void entry_fixture(bool private_chat) {
    commands_fixture();
    if(private_chat) fixture("setChatMenuButton","{\"ok\":true,\"result\":true}","\"type\":\"commands\"",200);
    send_fixture();
}

static void assert_entry(bool has_settings, int64_t chat) {
    cJSON *menu=cJSON_Parse(last_commands), *post=cJSON_Parse(last_message);
    assert(menu && post);
    assert(telegram_id(cJSON_GetObjectItemCaseSensitive(menu,"scope"),"chat_id")==chat);
    assert(telegram_id(post,"chat_id")==chat);
    const cJSON *commands=cJSON_GetObjectItemCaseSensitive(menu,"commands");
    const cJSON *markup=cJSON_GetObjectItemCaseSensitive(post,"reply_markup");
    const cJSON *keyboard=cJSON_GetObjectItemCaseSensitive(markup,"inline_keyboard");
    const cJSON *row=cJSON_GetArrayItem(keyboard,0);
    int count=has_settings?2:1;
    assert(cJSON_GetArraySize(commands)==count && cJSON_GetArraySize(keyboard)==1 && cJSON_GetArraySize(row)==count);
    for (int i=0;i<count;i++) {
        const cJSON *cmd=cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(commands,i),"command");
        const cJSON *button=cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(row,i),"callback_data");
        assert(cJSON_IsString(cmd) && !strcmp(cmd->valuestring,i?"settings":"status"));
        assert(cJSON_IsString(button) && !strcmp(button->valuestring,i?"home:settings":"home:status"));
    }
    cJSON_Delete(menu);cJSON_Delete(post);
}
static char *message_update(int id,const char *text,int64_t user,int64_t chat,int reply) {
    cJSON *root=cJSON_CreateObject(),*message=cJSON_CreateObject(),*from=cJSON_CreateObject(),*room=cJSON_CreateObject();
    cJSON_AddNumberToObject(root,"update_id",id);cJSON_AddItemToObject(root,"message",message);cJSON_AddNumberToObject(message,"message_id",id*10);
    cJSON_AddStringToObject(message,"text",text);cJSON_AddNumberToObject(message,"date",synced_time);
    cJSON_AddItemToObject(message,"from",from);cJSON_AddNumberToObject(from,"id",user);cJSON_AddBoolToObject(from,"is_bot",false);
    cJSON_AddStringToObject(from,"first_name","家族 <script>");
    cJSON_AddItemToObject(message,"chat",room);cJSON_AddNumberToObject(room,"id",chat);
    cJSON_AddStringToObject(room,"type",chat>0?"private":"group");
    if(reply) {cJSON *r=cJSON_CreateObject();cJSON_AddNumberToObject(r,"message_id",reply);cJSON_AddItemToObject(message,"reply_to_message",r);}
    char *json=cJSON_PrintUnformatted(root);cJSON_Delete(root);return json;
}
static void update_fixture(const char *json) {
    char *response=malloc(strlen(json)+40);assert(response);
    sprintf(response,"{\"ok\":true,\"result\":[%s]}",json);fixture("getUpdates",response,NULL,200);
}
static void poll(telegram_destination_t *dest) { const char *error=telegram_remote_poll(dest); assert(!error); if(read_index!=write_index) fprintf(stderr,"Unconsumed fixture %u/%u, next %s\n",read_index,write_index,fixtures[read_index].method); assert(read_index==write_index); }
static char *callback_update(int id,const char *action,int64_t user,const char *supplied_nonce,int supplied_message) {
    cJSON *sent=cJSON_Parse(last_message);assert(sent);
    int64_t chat_id=telegram_id(sent,"chat_id");assert(chat_id);

    const cJSON *keyboard=cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(sent,"reply_markup"),"inline_keyboard");
    const char *callback=NULL;
    const cJSON *row,*item;
    cJSON_ArrayForEach(row,keyboard) {
        cJSON_ArrayForEach(item,row) {
            const char *data=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item,"callback_data"));
            const char *tail=data?strrchr(data,':'):NULL;
            if(tail && !strcmp(tail+1,action)) callback=data;
        }
    }
    assert(callback && "The button must actually exist in the rendered Telegram keyboard");
    char data[64];
    if(supplied_nonce) snprintf(data,sizeof(data),"mr:%s:%s",supplied_nonce,action);
    else snprintf(data,sizeof(data),"%s",callback);
    cJSON_Delete(sent);
    cJSON *root=cJSON_CreateObject(),*q=cJSON_CreateObject(),*from=cJSON_CreateObject(),*m=cJSON_CreateObject(),*chat=cJSON_CreateObject();
    cJSON_AddNumberToObject(root,"update_id",id);cJSON_AddItemToObject(root,"callback_query",q);
    cJSON_AddStringToObject(q,"id","fixture-callback");cJSON_AddStringToObject(q,"data",data);
    cJSON_AddItemToObject(q,"from",from);cJSON_AddNumberToObject(from,"id",user);cJSON_AddBoolToObject(from,"is_bot",false);
    cJSON_AddItemToObject(q,"message",m);cJSON_AddNumberToObject(m,"message_id",supplied_message?supplied_message:(int)message_id);
    cJSON_AddItemToObject(m,"chat",chat);cJSON_AddNumberToObject(chat,"id",(double)chat_id);
    cJSON_AddStringToObject(chat,"type",chat_id>0?"private":"group");
    char *json=cJSON_PrintUnformatted(root);cJSON_Delete(root);return json;
}
static void click(telegram_destination_t *dest,int id,const char *action) {
    char *json=callback_update(id,action,2,NULL,0);update_fixture(json);free(json);
    fixture("answerCallbackQuery","{\"ok\":true,\"result\":true}",NULL,200);send_fixture();poll(dest);
}
static void recovery_state_tests(void)
{
    recovery_state_t s;
    // Detector work varies from a few ms to >500 ms on C3. Check the
    // boundary on both sides of publication, and count each window once.
    recovery_state_init(&s);
    for (int sec=1; sec<=30; ++sec) {
        int64_t start = sec * INT64_C(1000000);
        if (sec % 2) assert(observation_tick(start, sec-1, true, sec-1) == OBSERVATION_WAIT);
        assert(observation_tick(start + (sec%2 ? 530000 : 18000), sec-1, true, sec) == OBSERVATION_CURRENT);
        assert(recovery_state_step(&s, sec, true, true, true) == (sec==30));
        assert(observation_tick(start+900000, sec, true, sec) == OBSERVATION_WAIT);
    }
    assert(observation_tick(31850000, 30, true, 30) == OBSERVATION_MISSING);
    assert(observation_tick(32000000, 31, false, 32) == OBSERVATION_MISSING);
    assert(observation_tick(33000000, 32, true, -1) == OBSERVATION_WAIT);
    recovery_state_init(&s);
    assert(!recovery_state_step(&s, 0, false, true, true) && s.phase == RECOVERY_WIFI);
    assert(!recovery_state_step(&s, 10000, true, false, true) && s.phase == RECOVERY_CLOCK);
    for (int i=0; i<29; ++i) assert(!recovery_state_step(&s, 10001+i, true, true, true));
    assert(!recovery_state_step(&s, 10029, true, true, true)); // Duplicate second is not a sample.
    assert(recovery_state_step(&s, 10030, true, true, true));
    for (int i=0; i<4; ++i) assert(!recovery_state_step(&s, 10031+i, true, true, false));
    assert(recovery_state_step(&s, 10035, true, true, true)); // Short gaps retain qualification.
    for (int i=0; i<5; ++i) assert(!recovery_state_step(&s, 10036+i, false, true, false));
    for (int i=0; i<29; ++i) assert(!recovery_state_step(&s, 10041+i, true, true, true));
    assert(recovery_state_step(&s, 10070, true, true, true));
    assert(!recovery_state_step(&s, 20000, true, true, true)); // Unobserved scheduler gap.
    assert(!recovery_state_step(&s, 20001, true, false, true));
    assert(s.stable_seconds==0);
    wifi_retry_t r;
    wifi_retry_start(&r, 0);
    assert(wifi_retry_step(&r, 0)==WIFI_RETRY_CONNECT);
    assert(wifi_retry_step(&r, 29)==WIFI_RETRY_NONE);
    assert(wifi_retry_step(&r, 30)==WIFI_RETRY_DISCONNECT);
    wifi_retry_failed(&r,30); // The later driver event does not double the retry delay.
    assert(r.failures==1 && r.next_attempt==31);
    assert(wifi_retry_step(&r,30)==WIFI_RETRY_NONE);
    assert(wifi_retry_step(&r,31)==WIFI_RETRY_CONNECT);
    int64_t sec=31;
    for(unsigned i=2;i<20;++i) {
        wifi_retry_failed(&r,sec);
        assert(r.next_attempt>sec && r.next_attempt<=sec+60);
        sec=r.next_attempt;
        assert(wifi_retry_step(&r,sec)==WIFI_RETRY_CONNECT);
    }
    assert(r.failures==7);
    wifi_retry_connected(&r);
    assert(wifi_retry_step(&r,sec+10000)==WIFI_RETRY_NONE && !r.failures);
    wifi_retry_lost_ip(&r,sec);
    assert(wifi_retry_step(&r,sec+30)==WIFI_RETRY_DISCONNECT);
    puts("Recovery state verified: delayed router, 30 fresh seconds, clock gate, short/long CSI gaps, capped reconnect backoff and DHCP watchdog.");
}

static void recovery_counter_tests(void)
{
    recovery_state_t state; recovery_state_init(&state);
    notification_rules_t rules={0};
    notification_config_t config={.enabled=1,.all=1,.quiet_minutes=1,.streak_minutes=1};
    for(int sec=0;sec<=168;++sec) {
        bool observed=sec<39 || sec>=139;
        bool ready=recovery_state_step(&state,sec,true,true,observed);
        notification_signal_t signal=ready?SIGNAL_QUIET:SIGNAL_UNKNOWN;
        notification_result_t event=notification_rules_step(&rules,&config,1800000000+sec,sec,signal,SIGNAL_UNKNOWN,SIGNAL_UNKNOWN,false);
        assert(!event.match);
        if(sec<29) assert(rules.counts.quiet==0);
        if(sec>=38 && sec<168) assert(rules.counts.quiet==10);
        if(sec>=39 && sec<168) assert(rules.counts.streak==0);
    }
    assert(rules.counts.quiet==11 && rules.counts.streak==1);
    rules=(notification_rules_t){0};recovery_state_init(&state);
    for(int sec=0;sec<29;++sec) {
        bool ready=recovery_state_step(&state,sec,true,true,true);
        notification_rules_step(&rules,&config,1800010000+sec,sec,ready?SIGNAL_QUIET:SIGNAL_UNKNOWN,SIGNAL_UNKNOWN,SIGNAL_UNKNOWN,false);
    }
    assert(!rules.counts.quiet && !rules.counts.streak);
    puts("Legacy recovery rules verified: no warmup/outage time, no continuous streak across a gap, preserved earlier valid totals, fresh totals after restart.");
}

static bool recovery_tick(int64_t sec, bool connected, bool observed)
{
    now=sec*INT64_C(1000000);
    synced_time=1800000000+sec;
    return power_recovery_tick(sec, 1, connected, telegram_clock_ready(), observed);
}

static void recovery_bridge_tests(void)
{
    // Quiescent reinitialization models a new process with persistent NVS and a plausible RTC.
    telegram_settings_init(1);
    assert(telegram_configured() && !telegram_clock_ready());
    assert(power_recovery_init()==ESP_OK);
    telegram_settings_tick(0,false);
    assert(!clock_starts);
    clock_start_error = true;
    telegram_settings_tick(1,true);
    clock_start_error = false;
    telegram_settings_tick(30,true);
    assert(clock_starts==1);
    telegram_settings_tick(31,true);
    telegram_settings_tick(32,false);
    telegram_settings_tick(33,true);
    assert(clock_starts==2);
    recovery_status_t status;
    measurement_t meter;
    measurement_snapshot_t sample;
    measurement_link_t link = {.epoch = 1, .connected = true, .dns_active = true};
    start_measurement(&meter, link);
    for (int i=1;i<100;++i) {
        sample = steady_second(&meter, link, i);
        assert(!recovery_tick(i,true,sample.valid) && !task);
        power_recovery_status(&status);
        // One second of selection, four for the walk score, then 30 good observations.
        assert(sample.ready == (i >= WALK_SECONDS + RECOVERY_STABLE_SECONDS));
        assert(!strcmp(status.phase,"clock") && !status.stable_seconds);
    }
    clock_callback(NULL);
    assert(telegram_clock_ready());
    for (int i=100;i<129;++i) {
        sample = steady_second(&meter, link, i);
        assert(sample.ready && !recovery_tick(i,true,sample.valid) && !task);
    }
    power_recovery_status(&status);
    assert(status.stable_seconds==29);
    sample = steady_second(&meter, link, 129);
    assert(sample.ready && recovery_tick(129,true,sample.valid) && task);
    power_recovery_status(&status);assert(!strcmp(status.notice,"sending"));
    fixture("sendMessage","{\"ok\":false,\"parameters\":{\"retry_after\":120}}","本体が再起動",429);
    flush();
    sample = steady_second(&meter, link, 130);
    assert(sample.ready && recovery_tick(130,true,sample.valid));
    power_recovery_status(&status);assert(!strcmp(status.notice,"retry") && !task);
    // An unrelated automatic message cannot replace the tracked failure or mark recovery delivered.
    send_fixture();assert(telegram_send_notification(telegram_destination_revision(),"another notification")==ESP_OK);flush();
    for (int i=131;i<249;++i) {
        sample = steady_second(&meter, link, i);
        assert(sample.ready && recovery_tick(i,true,sample.valid) && !task);
    }
    // The provider's wait ends, but the internet path is still down. The
    // local radio keeps delivering usable samples throughout the next retry.
    sample = steady_second(&meter, link, 249);
    assert(sample.ready && recovery_tick(249,true,sample.valid) && task);
    http_fail_next = true;
    fixture("sendMessage","{}",NULL,200);
    flush();
    for (int i=250;i<310;++i) {
        sample = steady_second(&meter, link, i);
        assert(sample.ready && recovery_tick(i,true,sample.valid) && !task);
        power_recovery_status(&status);
        assert(!strcmp(status.notice,"retry"));
    }
    sample = steady_second(&meter, link, 310);
    assert(sample.ready && recovery_tick(310,true,sample.valid) && task);
    send_fixture();flush();
    recovery_tick(311,true,true);
    power_recovery_status(&status);assert(!strcmp(status.notice,"accepted"));
    for (int i=312;i<319;++i) assert(!recovery_tick(i,true,false));
    for (int i=319;i<349;++i) {
        assert(recovery_tick(i,true,true) == (i==348));
        assert(!task);
    }
    // A lease may have changed without an intervening disconnected tick.
    for (int i=349;i<379;++i) {
        assert(power_recovery_tick(i, 2, true, true, true) == (i==378));
        assert(!task);
    }
    for(int i=379;i<400;++i) {recovery_tick(i,true,true);assert(!task);}
    for(int i=400;i<410;++i) assert(!recovery_tick(i,false,false));
    power_recovery_status(&status);
    assert(!strcmp(status.phase,"wifi") && !status.stable_seconds);
    for(int i=410;i<440;++i) recovery_tick(i,true,true);
    assert(!task); // No repeat notice after a later connection gap in the same boot.
    // Restart preserves rules/travel, but discards earlier runtime counters and sync trust.
    notification_config_t cfg={.enabled=1,.all=1,.quiet_minutes=1};
    assert(notification_monitor_save(&cfg)==ESP_OK);
    assert(notification_travel_save(synced_time+3600,false)==ESP_OK);
    uint32_t until=notification_travel_until();
    notification_monitor_tick(440,true,SIGNAL_DETECTED,SIGNAL_QUIET,SIGNAL_UNKNOWN);
    notification_monitor_init(1);
    assert(notification_travel_until()==until);
    char body[640];notification_monitor_status(body,sizeof(body));
    assert(strstr(body,"\"walkNow\":0") && strstr(body,"\"quietNow\":0"));
    telegram_settings_init(1);
    assert(!telegram_clock_ready());
    assert(power_recovery_init()==ESP_OK);
    assert(!recovery_tick(0,true,true) && !task);
    clock_callback(NULL);
    for(int i=1;i<30;++i) assert(!recovery_tick(i,true,true));
    assert(recovery_tick(30,true,true) && task);
    fixture("sendMessage","{\"ok\":false}",NULL,403);flush();
    recovery_tick(31,true,true);power_recovery_status(&status);
    assert(!strcmp(status.notice,"failed"));
    for(int i=32;i<400;++i){recovery_tick(i,true,true);assert(!task);}
    // Changing the destination while startup is pending cancels the notice bound to the old chat.
    assert(power_recovery_init()==ESP_OK);
    verified_bot("{\"ok\":true,\"result\":{\"url\":\"\"}}");
    assert(telegram_settings_command("begin")==ESP_OK);flush();
    char status_body[640];telegram_settings_status(status_body,sizeof(status_body));
    cJSON *parsed=cJSON_Parse(status_body);assert(parsed);
    const char *pair_nonce=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(parsed,"nonce"));assert(pair_nonce);
    char update[512];snprintf(update,sizeof(update),
        "{\"ok\":true,\"result\":[{\"update_id\":1500,\"message\":{\"text\":\"/start %s\","
        "\"chat\":{\"id\":88,\"type\":\"private\"},\"from\":{\"id\":88,\"is_bot\":false}}}]}",pair_nonce);
    cJSON_Delete(parsed);
    fixture("getUpdates",update,NULL,200);send_fixture();
    assert(telegram_settings_command("lookup")==ESP_OK);flush();
    // Replacing the destination warns the previous chat, then saves the new one
    // in the worker. The pending startup notice must be cancelled afterwards.
    fixture("sendMessage","{\"ok\":true,\"result\":{\"message_id\":31}}","通知先がこのチャットから変更",200);
    assert(telegram_settings_command("confirm")==ESP_OK);
    flush();
    recovery_tick(400,true,true);power_recovery_status(&status);
    assert(!strcmp(status.notice,"changed") && !task);
    // No stale startup notice is sent when the device had no destination at startup.
    storage_ready=false;
    telegram_settings_init(1);clock_callback(NULL);assert(power_recovery_init()==ESP_OK);
    for(int i=0;i<100;++i){recovery_tick(i,true,true);assert(!task);}
    power_recovery_status(&status);assert(!strcmp(status.notice,"unregistered"));
    storage_ready=true;
    puts("Recovery bridge verified: uninterrupted measurement during delayed clock sync, retry_after and network failure, independent receipts, one accepted notice per boot, saved travel/rules, cleared counters and unregistered startup.");
}


static void motion_selection_tests(void)
{
    for (unsigned mask=1;mask<=DETECT_ALL;++mask) {
        for (unsigned a=0;a<3;++a) for (unsigned b=0;b<3;++b) for (unsigned c=0;c<3;++c) {
            notification_config_t cfg={.enabled=1,.signals=mask,.streak_minutes=1440};
            notification_rules_t state={0};
            notification_signal_t inputs[]={a,b,c};
            bool detected=false, quiet=true;
            for(unsigned i=0;i<3;++i)if(mask&(1U<<i)) {detected|=inputs[i]==SIGNAL_DETECTED;quiet&=inputs[i]==SIGNAL_QUIET;}
            notification_rules_step(&state,&cfg,1800000001,1,a,c,b,false);
            assert(state.counts.quiet==(unsigned)(quiet&&!detected));
            assert(state.counts.streak==(unsigned)(quiet&&!detected));
            assert(state.counts.walk==((mask&DETECT_WALK)&&a==SIGNAL_DETECTED ? 1U:0U));
            assert(state.counts.motion==((mask&DETECT_MOTION)&&b==SIGNAL_DETECTED ? 1U:0U));
            assert(state.counts.breath==((mask&DETECT_BREATH)&&c==SIGNAL_DETECTED ? 1U:0U));
        }
    }
    notification_config_t cfg={.enabled=1,.signals=DETECT_MOTION,.motion_count=2,.walk_count=999,.all=1};
    assert(notification_config_valid(&cfg));
    notification_counts_t counts={.motion=2};assert(notification_rules_match(&cfg,&counts,false));
    cfg.signals=DETECT_NONE;assert(!notification_config_valid(&cfg));cfg.enabled=0;assert(notification_config_valid(&cfg));
    cfg=(notification_config_t){.enabled=1,.signals=DETECT_MOTION,.walk_count=1};assert(!notification_config_valid(&cfg));
    cfg=(notification_config_t){.enabled=1,.signals=DETECT_MOTION,.motion_count=1};
    assert(notification_rules_match(&cfg,&(notification_counts_t){.motion=1},true));
    cfg=(notification_config_t){.enabled=1,.signals=DETECT_MOTION,.streak_minutes=1};
    assert(!notification_rules_match(&cfg,&(notification_counts_t){.streak=60},true));
    puts("All 7 detection selections, unknown observations, unselected counters, empty selection and travel verified.");
}

static void continuous_inactivity_tests(void)
{
    notification_config_t cfg = {.enabled=1, .summary=1, .all=1, .signals=DETECT_MOTION, .streak_minutes=4320};
    assert(notification_config_valid(&cfg));
    cfg.streak_minutes = 4321;
    assert(!notification_config_valid(&cfg));
    cfg.streak_minutes = 4320;
    cfg.quiet_minutes = 1441;
    assert(!notification_config_valid(&cfg));
    cfg.quiet_minutes = 0;
    cfg.start_minute = 22 * 60;
    cfg.end_minute = 7 * 60;
    assert(!notification_config_valid(&cfg));
    cfg.start_minute = cfg.end_minute = 0;

    // Start at noon JST. Count every second through three midnights and the following daily reset.
    const int64_t midnight = 20000LL * SECONDS_PER_DAY - 9 * 3600;
    const int64_t noon = midnight + 12 * 3600;
    notification_rules_t rules = {0};
    unsigned summaries = 0;
    for (unsigned t = 0; t <= 84 * 3600; ++t) {
        notification_result_t e = notification_rules_step(&rules, &cfg, noon+t, t,
            SIGNAL_UNKNOWN, SIGNAL_UNKNOWN, SIGNAL_QUIET, false);
        assert(e.match == (t + 1 == 72 * 3600));
        assert(rules.counts.streak == t + 1);
        assert(e.summary == (t % SECONDS_PER_DAY == 12 * 3600));
        if (e.summary) {
            assert(e.completed.streak == t && e.completed.quiet == (summaries ? SECONDS_PER_DAY : 12 * 3600));
            assert(rules.counts.quiet == 1 && rules.counts.quiet_valid == 1);
            ++summaries;
        }
    }
    assert(summaries == 4);

    // A reported streak must not block an independent daily OR condition or a new streak.
    notification_rules_t continued = rules;
    cfg.all = 0;
    cfg.quiet_minutes = 1;
    for (unsigned t = 1; t < 60; ++t) {
        notification_result_t daily = notification_rules_step(&rules, &cfg, noon+84*3600+t, 84*3600+t,
            SIGNAL_UNKNOWN, SIGNAL_UNKNOWN, SIGNAL_QUIET, false);
        assert(daily.match == (t == 59));
    }
    cfg.all = 1;
    cfg.quiet_minutes = 0;
    for (unsigned t = 1; t <= 1 + 72 * 3600; ++t) {
        notification_result_t next = notification_rules_step(&continued, &cfg, noon+84*3600+t, 84*3600+t,
            SIGNAL_UNKNOWN, SIGNAL_UNKNOWN, t == 1 ? SIGNAL_DETECTED : SIGNAL_QUIET, false);
        assert(next.match == (t == 1 + 72 * 3600));
    }

    // A missing tick, activity, unknown data or travel at midnight breaks continuity.
    cfg.streak_minutes = 1;
    rules = (notification_rules_t){0};
    for (int t = -59; t < 0; ++t) {
        notification_result_t e = notification_rules_step(&rules, &cfg, midnight+t, 100+t,
            SIGNAL_UNKNOWN, SIGNAL_UNKNOWN, SIGNAL_QUIET, false);
        assert(!e.match);
    }
    notification_rules_t before = rules;
    notification_result_t e = notification_rules_step(&rules, &cfg, midnight, 100,
        SIGNAL_UNKNOWN, SIGNAL_UNKNOWN, SIGNAL_QUIET, false);
    assert(e.summary && e.match && e.completed.streak == 59 && rules.counts.streak == 60);
    for (unsigned i = 0; i < 4; ++i) {
        rules = before;
        int skip = i == 0;
        notification_signal_t motion = i == 1 ? SIGNAL_DETECTED : i == 2 ? SIGNAL_UNKNOWN : SIGNAL_QUIET;
        e = notification_rules_step(&rules, &cfg, midnight+skip, 100+skip, SIGNAL_UNKNOWN, SIGNAL_UNKNOWN, motion, i == 3);
        assert(!e.match && rules.counts.streak == (unsigned)skip);
    }

    // An overnight schedule ends at its configured time, even with a quiet final sample.
    cfg.start_minute = 22 * 60;
    cfg.end_minute = 7 * 60;
    rules = (notification_rules_t){0};
    for (int t = -59; t <= 0; ++t) {
        e = notification_rules_step(&rules, &cfg, midnight+t, 100+t, SIGNAL_UNKNOWN, SIGNAL_UNKNOWN, SIGNAL_QUIET, false);
        assert(!e.summary && e.match == (t == 0));
    }
    e = notification_rules_step(&rules, &cfg, midnight+7*3600, 100+7*3600, SIGNAL_UNKNOWN, SIGNAL_UNKNOWN, SIGNAL_QUIET, false);
    assert(e.summary && !rules.active && !rules.counts.streak);
    puts("Continuous inactivity verified through 72 hours, daily summaries, interruptions and overnight schedules.");
}

static void selection_migration_tests(void)
{
    travel_saved=false;synchronized=true;synced_time=1800000000;
    struct {uint16_t start_minute,end_minute,walk_count,breath_count,quiet_minutes,streak_minutes;
            uint8_t enabled,summary,all,source;} old={.enabled=1,.all=1,.source=QUIET_WALK,.breath_count=99,.quiet_minutes=1440};
    _Static_assert(sizeof(old)==16,"Legacy NVS layout");
    memcpy(legacy_config,&old,16);legacy_config_present=true;rule_saved=false;
    legacy_limits[0]=123;legacy_limits[1]=456;legacy_limits_present=true;limits_present=false;
    notification_monitor_init(1);assert(!threshold_settings_init(1));
    notification_config_t cfg;uint32_t until;bool announce;
    notification_settings_get(&cfg,&until,&announce);
    assert(!cfg.signals && cfg.source==QUIET_WALK && cfg.breath_count==99 && !cfg.motion_count);
    thresholds_t limits;uint32_t rev=threshold_settings_get(&limits);
    assert(limits.walk==123 && limits.breath==456 && limits.motion==MOTION_LIMIT_DEFAULT);
    notification_monitor_tick(10000,true,SIGNAL_QUIET,SIGNAL_DETECTED,SIGNAL_DETECTED);
    char text[768];notification_monitor_status(text,sizeof(text));
    assert(strstr(text,"\"breathNow\":1") && strstr(text,"\"quietNow\":1") && strstr(text,"\"motionNow\":0"));
    cJSON *snapshot=cJSON_Parse(text);assert(cJSON_IsObject(snapshot));cJSON_Delete(snapshot);
    cfg.signals=DETECT_MOTION;cfg.motion_count=9;
    fail_commit=true;assert(notification_monitor_save(&cfg)==ESP_FAIL);
    limits.motion=77;assert(threshold_settings_save(limits,rev)==ESP_FAIL);fail_commit=false;
    notification_monitor_init(1);assert(!threshold_settings_init(1));
    notification_settings_get(&cfg,&until,&announce);threshold_settings_get(&limits);
    assert(!cfg.signals && limits.motion==MOTION_LIMIT_DEFAULT);
    cfg.signals=DETECT_MOTION;cfg.motion_count=9;
    assert(!notification_monitor_save(&cfg));limits.motion=77;assert(!threshold_settings_save(limits,rev));
    notification_monitor_init(1);assert(!threshold_settings_init(1));
    notification_settings_get(&cfg,&until,&announce);threshold_settings_get(&limits);
    assert(cfg.signals==DETECT_MOTION && cfg.motion_count==9 && limits.motion==77);
    assert(!memcmp(legacy_config,&old,16) && legacy_limits[0]==123 && legacy_limits[1]==456);
    puts("Old settings, independent legacy count conditions, failed writes, new selection/threshold persistence and rollback records verified.");
}

static void test_telegram_display(void)
{
    char section[640];
    detection_summary_t counts={.count={12,3,0},.minutes_ago={303,0,0},.complete=DETECT_MOTION};
    assert(telegram_history_text(TG_LANG_JA,&counts,section,sizeof(section)));
    assert(strstr(section,"横切り：12回（最後は約5時間前）") && strstr(section,"動き：3回（最後は1時間以内）"));
    assert(strstr(section,"呼吸の候補：計測不足") && strstr(section,"計測できた範囲"));
    counts.complete=DETECT_ALL;
    assert(telegram_history_text(TG_LANG_JA,&counts,section,sizeof(section)));
    assert(strstr(section,"呼吸の候補：0回") && !strstr(section,"計測できた範囲"));

    const struct { unsigned minutes; const char *when; } cases[] = {
        {0,"1時間以内"}, {1,"1時間以内"}, {59,"1時間以内"}, {60,"約1時間前"}, {89,"約1時間前"},
        {90,"約2時間前"}, {299,"約5時間前"}, {303,"約5時間前"}, {359,"約6時間前"},
    };
    for (size_t i=0;i<sizeof(cases)/sizeof(cases[0]);++i) {
        counts.minutes_ago[1]=cases[i].minutes;
        assert(telegram_history_text(TG_LANG_JA,&counts,section,sizeof(section)));
        char expected[256];
        snprintf(expected,sizeof(expected),"📊 検知の記録（直近6時間）\n横切り：12回（最後は約5時間前）"
                 "\n動き：3回（最後は%s）\n呼吸の候補：0回",cases[i].when);
        assert(!strcmp(section,expected));
    }
    // Missing coverage affects the footnote, never which signals appear.
    const telegram_text_t labels[]={TG_TEXT_CROSSING,TG_TEXT_MOTION,TG_TEXT_BREATHING};
    counts=(detection_summary_t){.count={12,3,7},.minutes_ago={303,0,180}};
    for (telegram_language_t lang=TG_LANG_JA;lang<TG_LANG_COUNT;++lang) {
        for (unsigned mask=0;mask<=DETECT_ALL;++mask) {
            counts.complete=mask;
            assert(telegram_history_text(lang,&counts,section,sizeof(section)));
            const char *line=section;
            for (unsigned i=0;i<HISTORY_SIGNALS;++i) {
                line=strchr(line,'\n');
                assert(line);
                ++line;
                const char *label=telegram_text(lang,labels[i]);
                assert(!strncmp(line,label,strlen(label)));
            }
            assert((strstr(section,telegram_text(lang,TG_TEXT_HISTORY_PARTIAL))!=NULL)==(mask!=DETECT_ALL));
            // The terminator must fit, including when the incomplete-count footnote is needed.
            char comparison[sizeof(section)];
            size_t length=strlen(section);
            assert(!telegram_history_text(lang,&counts,comparison,length));
            assert(telegram_history_text(lang,&counts,comparison,length+1));
            assert(!strcmp(section,comparison));
        }
    }

    notification_config_t cfg={.all=1,.signals=DETECT_ALL};
    assert(telegram_rules_text(TG_LANG_JA,&cfg,section,sizeof(section)));
    assert(strstr(section,"自動通知：オフ"));
    assert(strstr(section,"時間帯：終日（日本時間）"));
    assert(strstr(section,"横切り：使わない") && !strstr(section,"0回"));
    assert(strstr(section,"組み合わせ：すべて満たす"));
    assert(telegram_travel_text(TG_LANG_JA,0,false,section,sizeof(section)));
    assert(!strcmp(section,"🧳 旅行モード：オフ"));
    assert(telegram_travel_text(TG_LANG_JA,1800000000,true,section,sizeof(section)));
    assert(strstr(section,"🧳 旅行モード：オン\n"));
    assert(strstr(section,"再開予定：2027-01-15 17:00（日本時間）"));
    assert(strstr(section,"休止・再開のお知らせ：オン"));

    cfg=(notification_config_t){.enabled=1,.signals=DETECT_MOTION,.walk_count=4,.motion_count=2,.breath_count=3,
        .start_minute=22*60,.end_minute=6*60,.quiet_minutes=120,.streak_minutes=60};
    assert(telegram_rules_text(TG_LANG_JA,&cfg,section,sizeof(section)));
    assert(strstr(section,"22:00〜翌日06:00") && strstr(section,"組み合わせ：どれかを満たす"));
    assert(strstr(section,"横切り：使わない") && strstr(section,"動き：2回以上")
        && strstr(section,"呼吸の候補：使わない"));
    assert(strstr(section,"動きなし合計：120分以上"));
    // Legacy configurations keep their independent walk/breath count conditions.
    cfg.signals=0;cfg.source=QUIET_WALK;
    assert(telegram_rules_text(TG_LANG_JA,&cfg,section,sizeof(section)));
    assert(strstr(section,"横切り：4回以上") && strstr(section,"動き：使わない")
        && strstr(section,"呼吸の候補：3回以上"));

    // Each status and settings screen fits in its worker buffer in every language.
    counts=(detection_summary_t){.count={10800,10800,10800},.minutes_ago={359,359,359}};
    cfg=(notification_config_t){.signals=DETECT_ALL,.walk_count=10000,.motion_count=10000,.breath_count=10000,
        .quiet_minutes=1440,.streak_minutes=1440,.start_minute=1439,.end_minute=1438,.all=0,.summary=1};
    const telegram_measurement_t measurement = {.ready=true,.walk=INT32_MAX,.motion=INT32_MAX,.breath=INT32_MAX,
        .signals={.walk=SIGNAL_DETECTED,.motion=SIGNAL_DETECTED,.breath=SIGNAL_DETECTED},
        .walk_limit=WALK_LIMIT_MAX,.motion_limit=MOTION_LIMIT_MAX,.breath_limit=BREATH_LIMIT_MAX};
    const telegram_measurement_t confirmed = {.ready=true,.walk=75,.motion=80,.breath=850,
        .walk_limit=90,.motion_limit=40,.breath_limit=50,
        .signals={.walk=SIGNAL_DETECTED,.motion=SIGNAL_UNKNOWN,.breath=SIGNAL_QUIET}};
    assert(telegram_measurement_text(TG_LANG_JA,&confirmed,section,sizeof(section)));
    assert(strstr(section,"横切り：🟢 反応あり（強さ75／基準90）") && strstr(section,"動き：確認待ち") &&
           strstr(section,"呼吸の候補：⚪ 反応なし（強さ850／基準50）"));
    assert(notification_config_valid(&cfg));
    for (telegram_language_t language=TG_LANG_JA;language<TG_LANG_COUNT;++language) {
        assert(telegram_measurement_text(language,&measurement,section,sizeof(section)));
        size_t reply_size = strlen(section) + 7; // Three blank lines and the terminator.
        assert(telegram_history_text(language,&counts,section,sizeof(section)));
        reply_size += strlen(section);
        assert(telegram_rules_text(language,&cfg,section,sizeof(section)));
        size_t old_size = strlen(section) + strlen(telegram_text(language,TG_TEXT_LEGACY));
        notification_plan_t p=notification_plan_default();
        p.hit=p.idle=(notification_schedule_t){.enabled=1,.signals=DETECT_ALL,.start=1439,.end=1438,
                                              .exclude_start=1380,.exclude_end=90};
        p.walk=p.motion=p.breath=10000;
        p.minutes=1019;
        p.repeat_minutes=MAX_REPEAT_MINUTES;
        p.summary=1; p.summary_start=1439; p.summary_end=1438;
        assert(notification_plan_check(&p)==PLAN_OK);
        assert(telegram_plan_text(language,&p,section,sizeof(section)));
        assert(!telegram_plan_text(language,&p,section,8));
        size_t new_size=strlen(section)+strlen(telegram_text(language,TG_TEXT_HISTORY_RAW));
        reply_size += new_size>old_size ? new_size : old_size;
        notification_counts_t high={.walk=43200,.motion=43200,.breath=43200,.last_walk=86400,
            .last_motion=86400,.last_breath=86400,.walk_valid=86400,.breath_valid=86400,.motion_valid=86400,
            .streak=259200};
        char alert[TG_NOTIFICATION_SIZE];
        for(unsigned kind=0;kind<NOTICE_COUNT;++kind) {
            assert(telegram_alert_text(language,&p,kind,&high,alert,sizeof(alert)));
            assert(!telegram_alert_text(language,&p,kind,&high,alert,8));
        }
        assert(telegram_travel_text(language,UINT32_MAX,true,section,sizeof(section)));
        reply_size += strlen(section);
        assert(reply_size <= TG_STATUS_REPLY_SIZE);
    }
    assert(!telegram_history_text(TG_LANG_JA,&counts,section,8));
    assert(!telegram_rules_text(TG_LANG_JA,&cfg,section,8));
    assert(!telegram_travel_text(TG_LANG_JA,1,true,section,8));
}

// Language is a separate device preference, including before a chat is configured.
static void test_telegram_language(void)
{
    telegram_settings_init(1);
    assert(telegram_settings_language() == TG_LANG_JA);
    assert(telegram_settings_command("language zh") == ESP_ERR_INVALID_ARG);
    assert(language_writes == 0);
    assert(telegram_settings_command("language zh-Hans") == ESP_OK);
    assert(telegram_settings_command("language zh-Hans") == ESP_OK);
    assert(language_writes == 1);
    telegram_settings_init(1);
    assert(telegram_settings_language() == TG_LANG_ZH_HANS);
    char body[768];
    telegram_settings_status(body, sizeof(body));
    assert(strstr(body, "\"language\":\"zh-Hans\""));
    fail_commit = true;
    assert(telegram_settings_command("language es") == ESP_FAIL);
    assert(telegram_settings_language() == TG_LANG_ZH_HANS);
    fail_commit = false;
    assert(nvs_commit(1) == ESP_OK);
    telegram_settings_init(1);
    assert(telegram_settings_language() == TG_LANG_ZH_HANS);
    assert(telegram_settings_command("language ja") == ESP_OK);
    language_stored = UINT8_MAX;
    telegram_settings_init(1);
    assert(telegram_settings_language() == TG_LANG_JA);
    language_present = false;
    storage_ready = false;
}

static void brief_display_tests(void)
{
    detection_summary_t history = {.complete=DETECT_WALK|DETECT_MOTION};
    for (unsigned mask=0; mask<=DETECT_ALL; ++mask) {
        telegram_text_t expected = mask && !(mask & DETECT_BREATH) ? TG_TEXT_BRIEF_QUIET : TG_TEXT_BRIEF_INCOMPLETE;
        assert(!strcmp(telegram_brief_history_text(TG_LANG_JA,&history,mask),telegram_text(TG_LANG_JA,expected)));
    }
    history.count[1] = 4;
    assert(!strcmp(telegram_brief_history_text(TG_LANG_JA,&history,DETECT_ALL),telegram_text(TG_LANG_JA,TG_TEXT_BRIEF_ACTIVE)));
    assert(!strcmp(telegram_brief_history_text(TG_LANG_JA,&history,DETECT_WALK),telegram_text(TG_LANG_JA,TG_TEXT_BRIEF_QUIET)));
    assert(!strcmp(telegram_brief_history_text(TG_LANG_JA,&history,DETECT_NONE),telegram_text(TG_LANG_JA,TG_TEXT_BRIEF_INCOMPLETE)));
}

static void recent_history_tests(void)
{
    detection_history_t history = {0};
    detection_summary_t result;
    const int64_t start = 8300; // Both edges of the window are inside a word.
    const int window = HISTORY_SECONDS;
    assert(window == 6 * 60 * 60);
    detection_history_read(&history,start,&result);
    assert(!result.complete && !result.count[0]);
    for (int i = 0; i < window; ++i) {
        notification_signal_t motion = i < 12 || i == 100 || i >= window-2 ? SIGNAL_DETECTED : SIGNAL_QUIET;
        detection_history_record(&history,start+i,true, i == 0 ? SIGNAL_DETECTED : SIGNAL_QUIET,
                                 motion,SIGNAL_UNKNOWN);
        if (i == 3600 || i == window-2) {
            detection_history_read(&history,start+i,&result);
            assert(!result.complete && result.count[0] == 1 && result.minutes_ago[0] == i/60);
        }
    }
    detection_history_read(&history,start+window-1,&result);
    assert(result.complete == (DETECT_WALK|DETECT_MOTION));
    assert(result.count[0] == 1 && result.minutes_ago[0] == 359 && result.count[1] == 3);
    assert(!result.count[2]);
    // A query can cross the boundary before the next tick runs.
    detection_history_read(&history,start+window,&result);
    assert(!result.count[0] && result.count[1] == 3);
    for (int i = window; i <= window+12; ++i)
        detection_history_record(&history,start+i,true,SIGNAL_QUIET,SIGNAL_DETECTED,SIGNAL_UNKNOWN);
    detection_history_read(&history,start+window+12,&result);
    assert(!result.count[0] && result.count[1] == 2 && !result.minutes_ago[1]);
    // A missed tick breaks the evidence for a negative but does not split a continuous reaction.
    int64_t next = start+window+14;
    detection_history_record(&history,next,true,SIGNAL_QUIET,SIGNAL_DETECTED,SIGNAL_UNKNOWN);
    detection_history_read(&history,next,&result);
    assert(!result.complete && result.count[1] == 2);
    detection_history_record(&history,next,true,SIGNAL_DETECTED,SIGNAL_QUIET,SIGNAL_DETECTED);
    detection_history_read(&history,next,&result);
    assert(!result.count[0] && !result.count[2]); // Duplicate tick is ignored.
    detection_history_read(&history,next+window,&result);
    assert(!result.complete && !result.count[1]); // Six hours with no fresh samples.
    int64_t resume = next+window+300;
    detection_history_record(&history,resume,false,SIGNAL_DETECTED,SIGNAL_DETECTED,SIGNAL_DETECTED);
    for (int i = 1; i < window; ++i)
        detection_history_record(&history,resume+i,true,SIGNAL_QUIET,SIGNAL_QUIET,SIGNAL_QUIET);
    detection_history_read(&history,resume+window-1,&result);
    assert(!result.complete && !result.count[0] && !result.count[1] && !result.count[2]);
    detection_history_record(&history,resume+window,true,SIGNAL_QUIET,SIGNAL_QUIET,SIGNAL_QUIET);
    detection_history_read(&history,resume+window,&result);
    assert(result.complete == DETECT_ALL && !result.count[0] && !result.count[1] && !result.count[2]);
    // The shortest possible discrete episodes exercise every bit and the maximum count.
    for (int i = 1; i <= window; ++i) {
        notification_signal_t alternating = i % 2 ? SIGNAL_DETECTED : SIGNAL_QUIET;
        detection_history_record(&history,resume+window+i,true,alternating,alternating,SIGNAL_DETECTED);
    }
    detection_history_read(&history,resume+2*window,&result);
    assert(result.complete == DETECT_ALL);
    assert(result.count[0] == window/2 && result.count[1] == window/2 && result.count[2] == 1);
}

static void assert_sent_section(const char *expected)
{
    cJSON *body = cJSON_Parse(last_message);
    assert(body);
    const char *section = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "text"));
    size_t expected_length = strlen(expected);
    for (; section; ) {
        const char *end = strstr(section, "\n\n");
        size_t length = end ? (size_t)(end - section) : strlen(section);
        if (length == expected_length && !strncmp(section, expected, length)) break;
        section = end ? end + 2 : NULL;
    }
    assert(section);
    cJSON_Delete(body);
}

static void assert_brief_response(void)
{
    cJSON *body=cJSON_Parse(last_message);assert(body);
    const char *text=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body,"text"));assert(text);
    const char *settings = strstr(text, "\n\n🔔 通知の設定");
    assert(settings);
    size_t summary_length = (size_t)(settings - text);
    const telegram_text_t summaries[] = {TG_TEXT_BRIEF_ACTIVE, TG_TEXT_BRIEF_QUIET, TG_TEXT_BRIEF_INCOMPLETE};
    bool valid_summary = false;
    for (size_t i = 0; i < sizeof(summaries) / sizeof(summaries[0]); ++i) {
        const char *summary = telegram_text(TG_LANG_JA, summaries[i]);
        valid_summary |= strlen(summary) == summary_length && !strncmp(text, summary, summary_length);
    }
    assert(valid_summary);
    const char *hidden[]={"いまの様子","強さ","スコア","基準","しきい値","検知の記録"};
    for (unsigned i=0;i<sizeof(hidden)/sizeof(hidden[0]);++i) assert(!strstr(text,hidden[i]));
    cJSON_Delete(body);
}

static void status_view_tests(void)
{
    telegram_destination_t dest={0};
    strcpy(dest.token,token);strcpy(dest.user,"2");strcpy(dest.chat,"-1004294967361");
    strcpy(dest.kind,"group");strcpy(dest.bot,"MimamoriTestBot");
    clock_callback(NULL);
    char status[640];telegram_remote_status(&dest,status,sizeof(status));
    assert(strstr(status,"\"statusBrief\":false")); // The explicitly saved detailed view survives reinitialization.
    assert(telegram_remote_control(&dest,"enable")==ESP_OK);
    fixture("getUpdates","{\"ok\":true,\"result\":[]}",NULL,200);
    entry_fixture(!strcmp(dest.kind,"private"));poll(&dest);
    char *entry=strdup(last_message);unsigned entry_id=message_id;
    unsigned char access[sizeof(remote_saved)];memcpy(access,remote_saved,sizeof(access));
    notification_monitor_init(1);
    notification_config_t observed = {.all=1,.signals=DETECT_MOTION};
    assert(notification_monitor_save(&observed)==ESP_OK);
    notification_monitor_tick(now/1000000,true,SIGNAL_DETECTED,SIGNAL_DETECTED,SIGNAL_DETECTED);
    assert(!task);
    now += (5 * 3600) * INT64_C(1000000); // Still visible to the status button after five hours.
    telegram_destination_t unpaired={0};
    assert(telegram_remote_control(&unpaired,"display brief")==ESP_OK);
    assert(brief_present && brief_stored==1 && telegram_remote_enabled(&dest));
    assert(!memcmp(access,remote_saved,sizeof(access))); // The display preference does not grant/revoke operators.
    unsigned writes=brief_writes;
    assert(telegram_remote_control(&dest,"display brief")==ESP_OK && brief_writes==writes);
    assert(telegram_remote_control(&dest,"display invalid")==ESP_ERR_INVALID_ARG && brief_stored==1);
    char *click=callback_update(20000,"status",2,NULL,(int)entry_id);update_fixture(click);free(click);
    fixture("answerCallbackQuery","{\"ok\":true,\"result\":true}",NULL,200);send_fixture();poll(&dest);
    assert_brief_response();
    assert(strstr(last_message,"6時間以内にセンサーの反応がありました。"));
    assert(strstr(last_message,"反応があったら · オフ") && strstr(last_message,"動き ×1"));
    char *command=message_update(20001,"/status",2,strtoll(dest.chat,NULL,10),0);
    update_fixture(command);free(command);send_fixture();poll(&dest);assert_brief_response();
    command=message_update(20002,"/status",999,strtoll(dest.chat,NULL,10),0);
    update_fixture(command);free(command);poll(&dest); // No reply to an unauthorized user in brief mode either.
    // A crossing-only alert must not hide the motion and breathing history.
    const notification_config_t crossing_only={.enabled=1,.signals=DETECT_WALK,.walk_count=1};
    assert(notification_monitor_save(&crossing_only)==ESP_OK);
    assert(telegram_remote_control(&dest,"display detail")==ESP_OK && brief_stored==0);
    now += 180 * INT64_C(1000000);
    command=message_update(20003,"/status",2,strtoll(dest.chat,NULL,10),0);
    update_fixture(command);free(command);send_fixture();poll(&dest);
    const char *all_history="📊 検知の記録（直近6時間）\n横切り：1回（最後は約5時間前）\n"
                            "動き：1回（最後は約5時間前）\n呼吸の候補：1回（最後は約5時間前）\n"
                            "回数は計測できた範囲のものです。";
    assert_sent_section(all_history);
    assert(strstr(last_message,"反応があったら · オン") && strstr(last_message,"横切り ×1"));
    assert(!strstr(last_message,"動き ×") && !strstr(last_message,"呼吸の候補 ×"));
    assert(strstr(last_message,"📡 いまの様子") && strstr(last_message,"計測準備中"));
    free(last_message);last_message=strdup(entry);
    click=callback_update(20004,"status",2,NULL,(int)entry_id);update_fixture(click);free(click);
    fixture("answerCallbackQuery","{\"ok\":true,\"result\":true}",NULL,200);send_fixture();poll(&dest);
    assert_sent_section(all_history);
    assert(telegram_settings_command("language es") == ESP_OK);
    command=message_update(20005,"/status",2,strtoll(dest.chat,NULL,10),0);
    update_fixture(command);free(command);send_fixture();poll(&dest);
    const char *spanish_history="📊 Detecciones en las últimas 6 horas\nCruce: 1 (última hace aprox. 5 h)\n"
                                "Movimiento: 1 (última hace aprox. 5 h)\nPosible respiración: 1 (última hace aprox. 5 h)\n"
                                "Los recuentos solo incluyen los periodos observados.";
    assert_sent_section(spanish_history);
    assert(strstr(last_message,"📡 Lecturas actuales") && strstr(last_message,"🔔 Avisos (JST)"));
    observed.signals=DETECT_NONE;
    assert(notification_monitor_save(&observed)==ESP_OK);
    command=message_update(20006,"/status",2,strtoll(dest.chat,NULL,10),0);
    update_fixture(command);free(command);send_fixture();poll(&dest);
    assert_sent_section(spanish_history); // Both alerts off, no signals selected.
    assert(telegram_remote_control(&dest, "menu") == ESP_OK);
    fixture("getUpdates", "{\"ok\":true,\"result\":[]}", NULL, 200);
    entry_fixture(false); poll(&dest);
    assert(strstr(last_message, "Consultar estado") && strstr(last_message, "home:status"));
    assert(telegram_settings_command("language zh-Hans") == ESP_OK);
    send_fixture();
    assert(!telegram_send_test(&dest) && strstr(last_message, "测试通知"));
    telegram_reuse_end_cycle();
    assert(telegram_settings_command("language ja") == ESP_OK);

    observed = (notification_config_t){
        .enabled=1, .all=1, .signals=DETECT_MOTION, .motion_count=2,
        .start_minute=22*60, .end_minute=6*60, .quiet_minutes=60,
    };
    assert(notification_monitor_save(&observed) == ESP_OK);
    time_t previous_time = synced_time;
    uint32_t until = (uint32_t)synced_time + 3600;
    assert(notification_travel_save(until, false) == ESP_OK);
    assert(telegram_remote_control(&dest, "display detail") == ESP_OK && brief_stored == 0);
    writes = brief_writes;
    assert(telegram_remote_control(&dest, "display detail") == ESP_OK && brief_writes == writes);
    assert(telegram_remote_enabled(&dest) && !memcmp(access, remote_saved, sizeof(access)));
    char saved_rules[640];
    assert(telegram_rules_text(TG_LANG_JA, &observed, saved_rules, sizeof(saved_rules)));
    strlcat(saved_rules,telegram_text(TG_LANG_JA,TG_TEXT_LEGACY),sizeof(saved_rules));
    current_measurement = (telegram_measurement_t){
        .ready=true, .walk=92, .motion=20, .breath=900,
        .walk_limit=90, .motion_limit=40, .breath_limit=800,
        .signals={.walk=SIGNAL_DETECTED,.motion=SIGNAL_QUIET,.breath_blocked=true},
    };
    command = message_update(20007, "/status", 2, strtoll(dest.chat, NULL, 10), 0);
    update_fixture(command);
    free(command);
    send_fixture();
    poll(&dest);
    const char *measurement_section = strstr(last_message, "📡 いまの様子");
    const char *history_section = strstr(last_message, "📊 検知の記録（直近6時間）");
    const char *rules_section = strstr(last_message, "🔔 通知の設定");
    const char *travel_section = strstr(last_message, "🧳 旅行モード：オン");
    assert(measurement_section && history_section && rules_section && travel_section);
    assert(measurement_section < history_section && history_section < rules_section && rules_section < travel_section);
    assert(strstr(last_message,"🟢 計測中"));
    assert(strstr(last_message,"横切り：🟢 反応あり（強さ92／基準90）") && strstr(last_message,"呼吸の候補：動きの影響あり"));
    assert_sent_section(all_history);
    assert(strstr(last_message,"🔔 通知の設定\\n自動通知：オン") && strstr(last_message,"22:00〜翌日06:00"));
    assert(strstr(last_message,"動き：2回以上") && strstr(last_message,"🧳 旅行モード：オン"));
    assert_sent_section(saved_rules);
    char *detailed_reply = strdup(last_message);
    free(last_message);
    last_message = strdup(entry);
    click = callback_update(20008, "status", 2, NULL, (int)entry_id);
    update_fixture(click);
    free(click);
    fixture("answerCallbackQuery", "{\"ok\":true,\"result\":true}", NULL, 200);
    send_fixture();
    poll(&dest);
    assert(!strcmp(last_message, detailed_reply));
    free(detailed_reply);

    assert(telegram_remote_control(&dest, "display brief") == ESP_OK);
    command = message_update(20009, "/status", 2, strtoll(dest.chat, NULL, 10), 0);
    update_fixture(command);
    free(command);
    send_fixture();
    poll(&dest);
    assert_brief_response();
    assert_sent_section(saved_rules);
    assert(strstr(last_message, "動きなし通知：休止中"));

    assert(telegram_remote_control(&dest, "display detail") == ESP_OK);
    current_measurement.ready = false;
    synced_time = until;
    command = message_update(20010, "/status", 2, strtoll(dest.chat, NULL, 10), 0);
    update_fixture(command);
    free(command);
    send_fixture();
    poll(&dest);
    assert(strstr(last_message,"計測準備中\\n横切り：確認待ち") && !strstr(last_message,"強さ92"));
    assert(strstr(last_message,"🧳 旅行モード：オフ"));
    synced_time = previous_time;
    assert(notification_travel_save(0, false) == ESP_OK);
    assert(telegram_remote_init(1) == ESP_OK);
    telegram_remote_status(&dest, status, sizeof(status));
    assert(strstr(status, "\"statusBrief\":false"));
    brief_stored = 2; // A preview build stored the old layout as a separate preference.
    assert(telegram_remote_init(1) == ESP_OK);
    telegram_remote_status(&dest, status, sizeof(status));
    assert(strstr(status, "\"statusBrief\":false"));

    assert(telegram_remote_control(&dest,"display brief")==ESP_OK);
    fail_commit=true;
    assert(telegram_remote_control(&dest,"display detail")==ESP_FAIL);
    telegram_remote_status(&dest,status,sizeof(status));assert(strstr(status,"\"statusBrief\":true"));
    fail_commit=false;
    assert(nvs_commit(1)==ESP_OK && brief_stored==1); // A later commit cannot publish a failed preference change.
    brief_set_fail=true;
    assert(telegram_remote_control(&dest,"display detail")==ESP_FAIL);
    brief_set_fail=false;
    assert(telegram_remote_init(1)==ESP_OK);
    telegram_remote_status(&dest,status,sizeof(status));assert(strstr(status,"\"statusBrief\":true"));
    assert(telegram_remote_enabled(&dest) && !memcmp(access,remote_saved,sizeof(access)));
    assert(telegram_remote_control(&dest,"display detail")==ESP_OK);
    assert(telegram_remote_init(1)==ESP_OK);
    telegram_remote_status(&dest,status,sizeof(status));assert(strstr(status,"\"statusBrief\":false"));
    free(entry);
    puts("Status display verified: current rules in both replies, monitoring and six-hour history in Detail, language, permissions, failed-save rollback, and restart persistence.");
}

// The shared client must be reused inside one worker cycle, dropped at its end,
// and never carry a previous Bot token. A truncated reply must close it.
// The shared client is exercised through the bot-verification path, which
// issues two requests back to back (getMe, then getWebhookInfo).
static void automatic_notice_view_tests(void)
{
    const notification_config_t config = {.enabled=1,.all=1,.signals=DETECT_WALK,.walk_count=1};
    staged = (telegram_destination_t){.chat="2",.user="2",.kind="private",.bot="MimamoriTestBot"};
    strcpy(staged.token,token);
    stored = staged;
    storage_ready = true;
    telegram_settings_init(1);
    clock_callback(NULL);
    telegram_destination_t dest;
    assert(telegram_destination_get(&dest));
    char *first = NULL;
    const char *const formats[] = {"display brief", "display detail"};
    for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i) {
        notification_monitor_init(1);
        assert(notification_monitor_save(&config)==ESP_OK);
        assert(telegram_remote_control(&dest,formats[i])==ESP_OK);
        send_fixture(); fixtures[write_index-1].expected_field="反応がありました";
        notification_monitor_tick(1,true,SIGNAL_DETECTED,SIGNAL_QUIET,SIGNAL_QUIET);
        flush();
        assert(strstr(last_message,"横切り 1回") && strstr(last_message,"時間帯"));
        if (!i) first = strdup(last_message);
        else assert(first && !strcmp(first,last_message));
    }
    free(first);

    // Restore the 72-hour setting from NVS, then exercise the complete notification path.
    const notification_config_t long_rule = {.enabled=1,.signals=DETECT_MOTION,.streak_minutes=4320};
    assert(notification_monitor_save(&long_rule) == ESP_OK);
    notification_monitor_init(1);
    char status[640];
    notification_monitor_status(status, sizeof(status));
    assert(strstr(status, "\"streak\":4320") && strstr(status, "\"streakNow\":0"));
    time_t start = synced_time;
    for (int t = 1; t < 72 * 3600; ++t) {
        synced_time = start + t;
        notification_monitor_tick(t, true, SIGNAL_UNKNOWN, SIGNAL_UNKNOWN, SIGNAL_QUIET);
        assert(!task);
    }
    send_fixture(); fixtures[write_index-1].expected_field="連続 72時間00分";
    ++synced_time;
    notification_monitor_tick(72 * 3600, true, SIGNAL_UNKNOWN, SIGNAL_UNKNOWN, SIGNAL_QUIET);
    flush();
    assert(strstr(last_message,"反応がありません") && !strstr(last_message,"合計"));
    notification_monitor_status(status, sizeof(status));
    assert(strstr(status, "\"streakNow\":259200"));
    notification_monitor_init(1);
    notification_monitor_status(status, sizeof(status));
    assert(strstr(status, "\"streak\":4320") && strstr(status, "\"streakNow\":0"));
    synced_time = start;
}

static void notification_plan_bridge_tests(void)
{
    notification_config_t old={.enabled=1,.signals=DETECT_MOTION,.quiet_minutes=60,.motion_count=1};
    assert(notification_monitor_save(&old)==ESP_OK);
    notification_monitor_init(1);
    notification_snapshot_t s;
    uint32_t until; bool announce;
    old_plan=notification_plan_default();
    old_plan.version=3;
    old_plan.hit.enabled=1;
    old_plan.motion=4;
    old_plan.minutes=3;
    old_plan.idle.exclude_end=180;
    notification_monitor_init(1);
    notification_plan_get(&s,&until,&announce);
    assert(!s.legacy && s.plan.version==NOTIFY_PLAN_VERSION && s.plan.hit.enabled && !s.plan.repeat_minutes);
    assert(s.plan.motion==4 && s.plan.minutes==3 && s.plan.idle.exclude_end==180 && !plan_present);
    old_plan.version=0;
    notification_monitor_init(1);
    notification_plan_get(&s,&until,&announce);
    assert(s.legacy && s.previous.quiet_minutes==60 && s.plan.hit.enabled && !s.plan.idle.enabled);
    assert(notification_plan_save(&s.plan,s.revision,false)==ESP_ERR_INVALID_STATE);
    char payload[640];
    int n=snprintf(payload,sizeof(payload),
        "{\"v\":4,\"rev\":%lu,\"confirm\":1,\"hit\":1,\"repeat\":0,\"hitMask\":2,\"hitStart\":0,\"hitEnd\":0,"
        "\"hitFrom\":0,\"hitTo\":0,\"idle\":1,\"idleMask\":1,\"idleStart\":0,\"idleEnd\":0,"
        "\"idleFrom\":0,\"idleTo\":0,\"walk\":1,\"motion\":1,\"breath\":1,"
        "\"streak\":1,\"summary\":0,\"sumStart\":0,\"sumEnd\":0}",(unsigned long)s.revision);
    assert(n>0 && n<(int)sizeof(payload));
    assert(notification_plan_parse_save("{}",2)==ESP_ERR_INVALID_ARG);
    assert(notification_plan_parse_save(payload,n-1)==ESP_ERR_INVALID_ARG);
    char malformed[640];
    char *repeat=strstr(payload,"\"repeat\":0");
    assert(repeat);
    repeat+=strlen("\"repeat\":");
    const char *invalid[]={"4321", "-1", "0.5", "65536", "null", "1,\"repeat\":2"};
    for(unsigned i=0;i<sizeof(invalid)/sizeof(*invalid);++i) {
        snprintf(malformed,sizeof(malformed),"%.*s%s%s",(int)(repeat-payload),payload,invalid[i],repeat+1);
        assert(notification_plan_parse_save(malformed,strlen(malformed))==ESP_ERR_INVALID_ARG);
    }
    fail_commit=true;
    assert(notification_plan_parse_save(payload,n)==ESP_FAIL && !plan_present);
    fail_commit=false;
    assert(notification_plan_parse_save(payload,n)==ESP_OK && plan_present);
    assert(notification_plan_parse_save(payload,n)==ESP_ERR_INVALID_STATE);
    notification_monitor_init(1);
    notification_plan_get(&s,&until,&announce);
    assert(!s.legacy && s.plan.hit.enabled && s.plan.idle.enabled && s.plan.minutes==1);
    assert(saved_config.quiet_minutes==60 && !memcmp(&old,&saved_config,sizeof(old)));
    time_t base=synced_time;
    for(int t=1;t<=59;++t) {
        synced_time=base+t;
        notification_monitor_tick(t,true,SIGNAL_QUIET,SIGNAL_UNKNOWN,SIGNAL_QUIET);
        assert(!task);
    }
    // Different masks allow a simultaneous hit and 60 seconds of quiet on the other detector.
    synced_time=base+60;
    send_fixture(); fixtures[write_index-1].expected_field="反応がありました";
    notification_monitor_tick(60,true,SIGNAL_QUIET,SIGNAL_UNKNOWN,SIGNAL_DETECTED);
    flush();
    ++synced_time;
    send_fixture(); fixtures[write_index-1].expected_field="反応がありません";
    notification_monitor_tick(61,true,SIGNAL_QUIET,SIGNAL_UNKNOWN,SIGNAL_QUIET);
    flush();
    assert(notification_history_get(61,&(detection_summary_t){0})==(DETECT_WALK|DETECT_MOTION));
    s.plan.hit.enabled=0;
    assert(notification_plan_save(&s.plan,s.revision,false)==ESP_OK);
    assert(notification_plan_save(&s.plan,s.revision,false)==ESP_ERR_INVALID_STATE);
    notification_plan_get(&s,&until,&announce);
    assert(notification_plan_save(&s.plan,s.revision,false)==ESP_OK);
    notification_monitor_status(payload,sizeof(payload));
    assert(strstr(payload,"\"streakNow\":61") && strstr(payload,"\"hit\":0"));
    s.plan.minutes=2;
    fail_commit=true;
    assert(notification_plan_save(&s.plan,s.revision,false)==ESP_FAIL);
    fail_commit=false;
    notification_monitor_status(payload,sizeof(payload));
    assert(strstr(payload,"\"streakNow\":61") && strstr(payload,"\"streak\":1,"));
    assert(notification_travel_save(synced_time+120,false)==ESP_OK);
    notification_monitor_status(payload,sizeof(payload));
    assert(strstr(payload,"\"streakNow\":0"));
    assert(notification_travel_save(0,false)==ESP_OK);
    notification_plan_get(&s,&until,&announce);
    s.plan.idle.enabled=0;
    assert(notification_plan_save(&s.plan,s.revision,false)==ESP_OK);
    assert(notification_history_get(61,&(detection_summary_t){0})==(DETECT_WALK|DETECT_MOTION));
    // All four pending slots coexist while a previous send owns the worker.
    notification_plan_get(&s,&until,&announce);
    s.plan.hit.enabled=s.plan.idle.enabled=s.plan.summary=1;
    s.plan.minutes=1;
    assert(notification_plan_save(&s.plan,s.revision,false)==ESP_OK);
    const int64_t tick=now/1000000;
    const time_t midnight=20000LL*SECONDS_PER_DAY-9*3600;
    synced_time=midnight-59;
    assert(notification_travel_save(midnight+300,true)==ESP_OK);
    assert(notification_travel_save(0,false)==ESP_OK);
    send_fixture(); fixtures[write_index-1].expected_field="worker occupied";
    assert(telegram_send_notification(telegram_destination_revision(),"worker occupied")==ESP_OK);
    for(int t=0;t<=59;++t) {
        synced_time=midnight-59+t;
        notification_monitor_tick(tick+t,true,SIGNAL_QUIET,SIGNAL_UNKNOWN,t==59?SIGNAL_DETECTED:SIGNAL_QUIET);
    }
    notification_monitor_status(payload,sizeof(payload));
    assert(strstr(payload,"\"delivery\":\"queued\""));
    flush();
    const char *const expected[]={"反応がありました","反応がありません","時間帯の集計","旅行モードが終了"};
    for(int t=0;t<4;++t) {
        ++synced_time;
        send_fixture(); fixtures[write_index-1].expected_field=expected[t];
        notification_monitor_tick(tick+60+t,true,SIGNAL_QUIET,SIGNAL_UNKNOWN,SIGNAL_QUIET);
        flush();
    }
    notification_monitor_status(payload,sizeof(payload));
    assert(strstr(payload,"\"delivery\":\"accepted\""));
    // Starting travel cancels pending inactivity. A queued hit expires at 600 seconds.
    notification_monitor_init(1);
    send_fixture(); fixtures[write_index-1].expected_field="busy again";
    assert(telegram_send_notification(telegram_destination_revision(),"busy again")==ESP_OK);
    for(int t=0;t<60;++t) {
        ++synced_time;
        notification_monitor_tick(tick+100+t,true,SIGNAL_QUIET,SIGNAL_UNKNOWN,t==59?SIGNAL_DETECTED:SIGNAL_QUIET);
    }
    flush();
    assert(notification_travel_save(synced_time+1000,false)==ESP_OK);
    synced_time+=600;
    notification_monitor_tick(tick+759,true,SIGNAL_QUIET,SIGNAL_UNKNOWN,SIGNAL_QUIET);
    assert(!task);
    assert(notification_travel_save(0,false)==ESP_OK);
    // Excluded observations still go to the shared six-hour history.
    notification_plan_get(&s,&until,&announce);
    s.plan.hit.exclude_start=s.plan.idle.exclude_start=120;
    s.plan.hit.exclude_end=s.plan.idle.exclude_end=180;
    assert(notification_plan_save(&s.plan,s.revision,false)==ESP_OK);
    notification_monitor_init(1);
    synced_time=midnight+150*60;
    notification_monitor_tick(1,true,SIGNAL_DETECTED,SIGNAL_UNKNOWN,SIGNAL_DETECTED);
    detection_summary_t observed;
    notification_history_get(1,&observed);
    assert(observed.count[0]==1 && observed.count[1]==1 && !task);
    notification_monitor_status(payload,sizeof(payload));
    assert(strstr(payload,"\"motionNow\":0") && strstr(payload,"\"streakNow\":0"));
    // A repeat notification needs a fresh onset. Suppressed hits stay in history
    // and still reset the independent idle clock, including after an unchanged save.
    notification_plan_get(&s,&until,&announce);
    s.plan.summary=0;
    s.plan.hit.signals=s.plan.idle.signals=DETECT_WALK;
    s.plan.repeat_minutes=1;
    s.plan.minutes=2;
    assert(notification_plan_save(&s.plan,s.revision,false)==ESP_OK);
    notification_monitor_init(1);
    notification_plan_get(&s,&until,&announce);
    assert(s.plan.repeat_minutes==1);
    for (int t=0;t<=181;t++) {
        synced_time=midnight+7*3600+t;
        bool hit=t==0 || t==20 || (t>=58 && t<=61) || t==66;
        if (t==0 || t==66) {
            send_fixture();
            fixtures[write_index-1].expected_field="反応がありました";
        }
        notification_monitor_tick(t+1,true,hit?SIGNAL_DETECTED:SIGNAL_QUIET,SIGNAL_UNKNOWN,SIGNAL_QUIET);
        if (t==0 || t==66) flush();
        else assert(!task);
        if (t==30) assert(notification_plan_save(&s.plan,s.revision,false)==ESP_OK);
        if (t==90) {
            s.plan.repeat_minutes=7;
            fail_commit=true;
            assert(notification_plan_save(&s.plan,s.revision,false)==ESP_FAIL);
            fail_commit=false;
            assert(notification_plan_save(&s.plan,s.revision,false)==ESP_OK);
        }
    }
    notification_monitor_status(payload,sizeof(payload));
    assert(strstr(payload,"\"repeat\":7") && strstr(payload,"\"streakNow\":115"));
    notification_history_get(182,&observed);
    assert(observed.count[0]==4);
    notification_monitor_init(1);
    notification_plan_get(&s,&until,&announce);
    assert(s.plan.repeat_minutes==7);
    old_plan.version=3; // Invalid current records must not silently reactivate old alerts.
    saved_plan.version=0;
    notification_monitor_init(1);
    notification_plan_get(&s,&until,&announce);
    assert(!s.legacy && !s.plan.hit.enabled && !s.plan.idle.enabled && !s.plan.summary);
    synced_time=base;
    plan_present=false;
    old_plan.version=0;
    notification_monitor_init(1);
    puts("V3 to V4 migration, repeat interval and idle independence, guarded flat JSON, simultaneous delivery, independent saves, travel and rollback verified.");
}

static void idle_recovery_tests(void)
{
    const time_t base = synced_time;
    assert(!plan_present);
    saved_plan = notification_plan_default();
    saved_plan.idle.enabled = 1;
    plan_present = true;
    notification_monitor_init(1);
    recovery_state_t local, monitor;
    recovery_state_init(&local);
    recovery_state_init(&monitor);
    debug_log_t *log = debug_log_create(0, 5);
    debug_export_t view;
    char status[1024];
    // Use both real recovery gates. Seconds 51..65 span two CSV rows.
    measurement_snapshot_t s = {.link={.connected=true, .epoch=3}};
    for (int t=1; t<=151; ++t) {
        synced_time = base + t;
        s.second = t;
        s.valid = !(t>=51 && t<=65) && !(t>=96 && t<=121);
        s.ready = recovery_measurement_step(&local, t, true, s.valid);
        bool ready = recovery_state_step(&monitor, t, true, true, s.valid);
        s.signals = s.valid ? (detection_signals_t){.walk=SIGNAL_QUIET, .motion=SIGNAL_QUIET}
                            : (detection_signals_t){0};
        if (t==66) s.signals.motion = SIGNAL_UNKNOWN; // still warming up
        idle_diagnostics_t idle = notification_monitor_sample(&s, ready);
        assert(!task && idle.missing==!s.valid && !idle.gap_reset);
        debug_log_record(log, &s, (thresholds_t){110,120,150}, 80000, idle);
        if (t==94 || t==95 || t==121 || t==150 || t==151) {
            notification_monitor_status(status, sizeof(status));
            const char *streak = t==94 ? "\"streakNow\":21," : t==151 ? "\"streakNow\":23," :
                                 "\"streakNow\":22,";
            assert(strstr(status, streak));
        }
        if (t==150) {
            assert(debug_log_snapshot(log, &view) && view.max_gap_s==26);
            assert(view.oldest.gap_max_s==10 && view.oldest.idle_hold_max_s==10 && !view.oldest.idle_gap_resets);
            assert(view.newest.gap_max_s==26 && view.newest.idle_hold_max_s==55 && !view.newest.idle_gap_resets);
            char line[DEBUG_CSV_LINE];
            assert(debug_csv_row(&view, 2, &view.newest, 0, line, sizeof(line))>0);
            assert(strstr(line, ",26,55,0,26,0,0,0,,22\r\n"));
        }
    }
    // A reconnect between ticks consumes one recovery second, no offline
    // second, and records both edges. Calibration still clears the streak.
    ++s.link.epoch;
    ++s.second; ++synced_time;
    idle_diagnostics_t idle = notification_monitor_sample(&s, false);
    assert(!idle.gap_reset && idle.held_seconds==1 && idle.streak_seconds==23);
    assert(idle.wifi_disconnect && idle.wifi_reconnect && !idle.wifi_offline);
    ++s.second; ++synced_time;
    assert(notification_monitor_sample(&s, true).streak_seconds==24);
    s.calibrating = true;
    ++s.second; ++synced_time;
    idle = notification_monitor_sample(&s, true);
    assert(!idle.gap_reset && idle.reset_reasons==IDLE_RESET_CALIBRATION);
    notification_monitor_status(status, sizeof(status));
    assert(strstr(status, "\"streakNow\":0,"));
    debug_log_destroy(log);
    synced_time = base;
    plan_present = false;
    notification_monitor_init(1);
    puts("Idle timer verified with local and notification recovery gates, CSV across minutes, link change and calibration.");
}

static idle_diagnostics_t wifi_tick(measurement_snapshot_t *s, bool connected, bool valid, bool ready)
{
    if (s->link.connected!=connected) ++s->link.epoch;
    s->link.connected = connected;
    s->valid = valid;
    s->ready = ready;
    s->signals = valid ? (detection_signals_t){.walk=SIGNAL_QUIET, .motion=SIGNAL_QUIET}
                       : (detection_signals_t){0};
    ++synced_time;
    ++s->second;
    return notification_monitor_sample(s, ready);
}

// Run both real recovery gates, stopping just before the first qualified tick.
static void wifi_pause_until_ready(measurement_snapshot_t *s, int down, int no_csi, unsigned reason, bool alert)
{
    recovery_state_t local, monitor;
    recovery_state_init(&local);
    recovery_state_init(&monitor);
    unsigned resets = 0;
    for (int t=1; t<=down+no_csi+30; ++t) {
        bool connected = t>down, valid = t>down+no_csi;
        bool ready = recovery_measurement_step(&local,s->second+1,connected,valid);
        bool notify = recovery_state_step(&monitor,s->second+1,connected,true,valid);
        if (t==down+no_csi+30) {
            assert(ready && notify && resets==(reason!=0));
            return;
        }
        assert(!ready && !notify);
        idle_diagnostics_t d = wifi_tick(s,connected,valid,false);
        assert(d.wifi_offline==!connected && d.wifi_disconnect==(t==1) && d.wifi_reconnect==(t==down+1));
        if (d.gap_reset) {
            ++resets;
            assert(t==301 && d.reset_reasons==reason && d.interrupted_streak && !d.streak_seconds);
        }
        assert(!!task==(alert && t>=301 && connected));
    }
}

static void check_settings_revisions(void)
{
    notification_monitor_init(1);
    notification_snapshot_t screen;
    uint32_t until;
    bool announce;
    notification_plan_get(&screen,&until,&announce);
    char body[128];
    int n=snprintf(body,sizeof(body),"{\"until\":%ld,\"announce\":false,\"rev\":%u}",
                   (long)synced_time+3600,screen.revision);
    assert(notification_travel_update(synced_time+86400,false,screen.revision)==ESP_OK);
    assert(notification_travel_parse_save(body,n)==ESP_ERR_INVALID_STATE);
    assert(notification_travel_update(0,false,0)==ESP_ERR_INVALID_STATE);
    const char *bad[] = {"{\"until\":0,\"announce\":false}", "{\"until\":0,\"announce\":false,\"rev\":0}",
        "{\"until\":0,\"announce\":false,\"rev\":2.1}", "{\"until\":0,\"announce\":true,\"rev\":1,\"rev\":2}",
        "{\"until\":0,\"announce\":true,\"rev\":{}}"};
    for (unsigned i=0; i<sizeof(bad)/sizeof(*bad); ++i)
        assert(notification_travel_parse_save(bad[i],strlen(bad[i]))==ESP_ERR_INVALID_ARG);
    notification_plan_get(&screen,&until,&announce);
    assert(until==synced_time+86400 && !announce);
    n=snprintf(body,sizeof(body),"{\"until\":0,\"announce\":false,\"rev\":%u}",screen.revision);
    assert(notification_travel_parse_save(body,n)==ESP_OK && !notification_travel_until());

    thresholds_t initial, draft, updated;
    uint32_t rev=threshold_settings_get(&initial), expected;
    const char *invalid[]={"1,2","1,2,3","1,2,3,","1,2,3,0","1,2,3,4294967297",
                           "1,2,3,1,1","1,2,3,1x","-1,2,3,1","3001,2,3,1"};
    for (unsigned i=0; i<sizeof(invalid)/sizeof(*invalid); ++i)
        assert(!threshold_settings_parse(invalid[i],strlen(invalid[i]),&draft,&expected));
    n=snprintf(body,sizeof(body),"110,150,120,%u",rev);
    assert(threshold_settings_parse(body,n,&draft,&expected) && expected==rev);
    assert(draft.walk==110 && draft.breath==150 && draft.motion==120);
    updated=initial;
    updated.walk=initial.walk==222 ? 223 : 222;
    assert(threshold_settings_save(updated,rev)==ESP_OK);
    assert(threshold_settings_save(draft,expected)==ESP_ERR_INVALID_STATE);
    assert(threshold_settings_save(draft,0)==ESP_ERR_INVALID_STATE);
    rev=threshold_settings_get(&draft);
    assert(draft.walk==updated.walk && threshold_settings_save(initial,rev)==ESP_OK);
    puts("Stale travel and threshold submissions, invalid revisions and fresh saves verified.");
}

static void reject_alert(const measurement_snapshot_t *s, int delay, const char *field)
{
    now=s->second*INT64_C(1000000);
    char reply[96];
    snprintf(reply,sizeof(reply),"{\"ok\":false,\"parameters\":{\"retry_after\":%d}}",delay);
    fixture("sendMessage",reply,field,429);
    flush();
}

static void check_alert_delivery(void)
{
    const int64_t was=now;
    const time_t base=synced_time;
    synced_time=20000LL*SECONDS_PER_DAY+3600;
    saved_plan=notification_plan_default();
    saved_plan.idle.enabled=1;
    saved_plan.minutes=1;
    plan_present=true;
    measurement_snapshot_t s={.link={.connected=true,.epoch=1}};
    notification_monitor_init(1);
    for (int i=1; i<=60; ++i) wifi_tick(&s,true,true,true);
    reject_alert(&s,45,"反応がありません");
    // A restart notice can finish between the failure and the next monitor tick.
    uint32_t boot;
    assert(telegram_send_tracked_notification(telegram_destination_revision(),"restart",&boot)==ESP_OK);
    send_fixture();flush();
    for (int i=1; i<=45; ++i) {
        wifi_tick(&s,true,true,true);
        assert(!!task==(i==45));
    }
    send_fixture();fixtures[write_index-1].expected_field="反応がありません";flush();
    assert(telegram_notification_receipt(boot).state==TG_RECEIPT_ACCEPTED);
    for (int i=0; i<SECONDS_PER_DAY; ++i) {
        wifi_tick(&s,true,true,true);
        assert(!task);
    }

    // Two retries at most, never after the original ten-minute window.
    // An uncertain network outcome or a permanent rejection is terminal.
    enum { LIMIT, NETWORK, DENIED, EXPIRED, TRAVEL, UNPAIRED, ACTIVITY };
    for (int mode=LIMIT; mode<=ACTIVITY; ++mode) {
        notification_monitor_init(1);
        for (int i=0; i<60; ++i) wifi_tick(&s,true,true,true);
        if (mode==NETWORK) { http_fail_next=true;fixture("sendMessage","{}",NULL,200);flush(); }
        else if (mode==DENIED) { fixture("sendMessage","{\"ok\":false}",NULL,403);flush(); }
        else reject_alert(&s,mode==EXPIRED ? 600 : 1,"反応がありません");
        if (mode==TRAVEL) assert(notification_travel_save(synced_time+1000,false)==ESP_OK);
        if (mode==UNPAIRED) {
            storage_ready=false;telegram_settings_init(1);clock_callback(NULL);
            assert(!telegram_destination_revision());
        }
        for (int i=1; i<=610; ++i) {
            if (mode==ACTIVITY && i==1) {
                ++synced_time;
                notification_monitor_tick(++s.second,true,SIGNAL_DETECTED,SIGNAL_UNKNOWN,SIGNAL_QUIET);
            } else wifi_tick(&s,true,true,true);
            if (mode==LIMIT && (i==30 || i==60)) reject_alert(&s,1,"反応がありません");
            else assert(!task);
            if (mode==UNPAIRED && i==1) {
                storage_ready=true;telegram_settings_init(1);clock_callback(NULL);
            }
            if (mode==ACTIVITY && i==60) break; // A new quiet streak has its own notification.
        }
        if (mode==TRAVEL) assert(notification_travel_save(0,false)==ESP_OK);
    }

    // An alert waiting for the worker must also wait for real measurements.
    notification_monitor_init(1);
    for (int i=0; i<59; ++i) wifi_tick(&s,true,true,true);
    send_fixture();assert(telegram_send_notification(telegram_destination_revision(),"busy")==ESP_OK);
    wifi_tick(&s,true,true,true);flush();
    wifi_pause_until_ready(&s,160,1,0,false);
    wifi_tick(&s,true,true,true);
    send_fixture();fixtures[write_index-1].expected_field="反応がありません";flush();

    saved_plan.minutes=1440;
    notification_monitor_init(1);
    wifi_tick(&s,true,true,true);
    wifi_pause_until_ready(&s,301,1,IDLE_RESET_WIFI,true);
    wifi_tick(&s,true,true,true);
    reject_alert(&s,30,"計測が中断しました");
    for (int i=1; i<=30; ++i) {
        wifi_tick(&s,true,true,true);
        assert(!!task==(i==30));
    }
    send_fixture();fixtures[write_index-1].expected_field="計測が中断しました";flush();
    wifi_pause_until_ready(&s,301,1,IDLE_RESET_WIFI,false);
    wifi_tick(&s,true,true,true);assert(!task);

    // A rejected interruption past its deadline must not use up today's allowance.
    notification_monitor_init(1);
    wifi_tick(&s,true,true,true);
    wifi_pause_until_ready(&s,301,1,IDLE_RESET_WIFI,true);
    wifi_tick(&s,true,true,true);
    reject_alert(&s,600,"計測が中断しました");
    for (int i=0; i<610; ++i) { wifi_tick(&s,true,true,true); assert(!task); }
    wifi_pause_until_ready(&s,301,1,IDLE_RESET_WIFI,true);
    wifi_tick(&s,true,true,true);
    send_fixture();fixtures[write_index-1].expected_field="計測が中断しました";flush();

    now=was;synced_time=base;plan_present=false;
    notification_monitor_init(1);
    puts("Automatic delivery verified: 429, expiry, retry cap, cancellation, ambiguity, independent receipts and JST limit.");
}

static void offline_timeout(measurement_snapshot_t *s)
{
    for (int t=1; t<=301; ++t) {
        idle_diagnostics_t d=wifi_tick(s,false,false,false);
        assert(!task && d.gap_reset==(t==301));
    }
}

static void interruption_tests(void)
{
    const time_t base = synced_time;
    const time_t midnight = 20001LL*SECONDS_PER_DAY-9*3600;
    synced_time = midnight-1700;
    saved_plan = notification_plan_default();
    saved_plan.idle.enabled = 1;
    plan_present = true;
    notification_monitor_init(1);
    measurement_snapshot_t s = {.link={.connected=true,.epoch=1}};
    assert(wifi_tick(&s,true,true,true).streak_seconds==1);
    wifi_pause_until_ready(&s,270,1,0,false);
    assert(wifi_tick(&s,true,true,true).streak_seconds==2 && !task);

    // More than ten minutes offline after reset must not expire the alert.
    // The first connected tick can send it even without valid CSI.
    wifi_pause_until_ready(&s,950,1,IDLE_RESET_WIFI,true);
    send_fixture(); fixtures[write_index-1].expected_field="計測が中断しました";
    flush();
    assert(strstr(last_message,"0時間15分50秒") && strstr(last_message,"0時間00分02秒"));
    assert(wifi_tick(&s,true,true,true).streak_seconds==1);
    // CSI and Wi-Fi share the same accepted-notice limit.
    for (int t=1; t<=301; ++t) {
        idle_diagnostics_t d=wifi_tick(&s,true,false,false);
        assert(!task && d.gap_reset==(t==301));
    }
    assert(wifi_tick(&s,true,true,true).streak_seconds==1 && !task && synced_time<midnight);

    // The next incident crosses JST midnight. Queue behind the busy worker.
    for (int t=1; t<=300; ++t) {
        idle_diagnostics_t d=wifi_tick(&s,true,false,false);
        assert(!task && !d.gap_reset && d.held_seconds==t);
    }
    assert(synced_time>=midnight);
    send_fixture();
    assert(telegram_send_notification(telegram_destination_revision(),"occupied")==ESP_OK);
    assert(wifi_tick(&s,true,false,false).reset_reasons==IDLE_RESET_GAP);
    flush();
    send_fixture(); fixtures[write_index-1].expected_field="0時間05分01秒";
    assert(!wifi_tick(&s,true,false,false).streak_seconds);
    flush();
    assert(strstr(last_message,"計測が中断しました") && !strstr(last_message,"復旧しました"));
    for (int i=0; i<600; ++i) {
        idle_diagnostics_t d=wifi_tick(&s,true,false,false);
        assert(!task && !d.gap_reset && !d.streak_seconds);
    }
    assert(wifi_tick(&s,true,true,true).streak_seconds==1 && !task);

    // A real settings change and travel both discard a waiting interruption.
    synced_time += SECONDS_PER_DAY;
    wifi_tick(&s,true,true,true);
    offline_timeout(&s);
    assert(notification_travel_save(synced_time+300,false)==ESP_OK);
    assert(notification_travel_save(0,false)==ESP_OK);
    assert(!wifi_tick(&s,true,false,false).streak_seconds && !task);
    assert(wifi_tick(&s,true,true,true).streak_seconds==1 && !task);
    offline_timeout(&s);
    notification_snapshot_t snapshot;
    uint32_t until;
    bool announce;
    notification_plan_get(&snapshot,&until,&announce);
    snapshot.plan.idle.enabled=0;
    assert(notification_plan_save(&snapshot.plan,snapshot.revision,false)==ESP_OK);
    assert(!wifi_tick(&s,true,true,true).streak_seconds && !task);
    wifi_pause_until_ready(&s,301,1,0,false);
    assert(!wifi_tick(&s,true,true,true).streak_seconds && !task);

    // Pairing mid-pause must not deliver an earlier unpaired incident.
    saved_plan.idle.enabled=1;
    notification_monitor_init(1);
    storage_ready=false;telegram_settings_init(1);clock_callback(NULL);
    assert(!telegram_destination_revision());
    assert(wifi_tick(&s,true,true,true).streak_seconds==1);
    for (int t=1; t<=301; ++t) {
        if (t==100) {
            storage_ready=true;telegram_settings_init(1);clock_callback(NULL);
            assert(telegram_destination_revision());
        }
        idle_diagnostics_t d=wifi_tick(&s,true,false,false);
        assert(!task && d.gap_reset==(t==301));
    }
    synced_time = base;
    plan_present = false;
    notification_monitor_init(1);
    puts("Interruption alerts verified: offline delay, CSI while online, queued Telegram, JST limit, travel and cancellation.");
}

// Feed the selector and detector as well as the two recovery gates. The
// first frames after an epoch change do not yet yield a valid walk score.
static void wifi_measurement_tests(void)
{
    const time_t base = synced_time;
    saved_plan = notification_plan_default();
    saved_plan.idle.enabled = 1;
    saved_plan.idle.signals = DETECT_WALK;
    plan_present = true;
    for (int extra=0; extra<=1; ++extra) {
        const int down = 300 - (WALK_SECONDS + RECOVERY_STABLE_SECONDS - 1) + extra;
        const int before = 60, last = before + 300 + extra + 1;
        measurement_t meter;
        measurement_link_t link = {.connected=true,.dns_active=true,.epoch=1};
        measurement_snapshot_t s;
        start_measurement(&meter,link);
        notification_monitor_init(1);
        assert(power_recovery_init()==ESP_OK);
        unsigned previous = 0;
        for (int t=1; t<=last; ++t) {
            if (t==before+1 || t==before+down+1) {
                ++link.epoch;
                link.connected = !link.connected;
                assert(measurement_step(&meter,(t-1)*INT64_C(1000000)+1,link,NULL,&s)==MEASUREMENT_INVALIDATED);
            }
            if (link.connected) s=steady_second(&meter,link,t);
            else assert(measurement_step(&meter,t*INT64_C(1000000),link,NULL,&s)==MEASUREMENT_SECOND);
            measurement_decide(&meter,&s,(thresholds_t){110,120,150},1);
            synced_time=base+t;
            if (t==WALK_SECONDS+RECOVERY_STABLE_SECONDS) {
                send_fixture();
                fixtures[write_index-1].expected_field="本体が再起動";
            }
            bool ready = power_recovery_tick(t,link.epoch,link.connected,true,s.valid);
            if (t==WALK_SECONDS+RECOVERY_STABLE_SECONDS) flush();
            if (extra && t==last-1) {
                send_fixture();
                fixtures[write_index-1].expected_field="計測が中断しました";
            }
            idle_diagnostics_t d = notification_monitor_sample(&s,ready);
            if (t==before) {
                previous=d.streak_seconds;
                assert(previous>0);
            }
            if (t>before && t<last) {
                assert(!ready && !s.ready && d.held_seconds==t-before);
                assert(d.gap_reset==(extra && t==last-1));
                assert(d.streak_seconds==(d.gap_reset ? 0 : previous));
                if (d.gap_reset) {
                    assert(d.reset_reasons==IDLE_RESET_WIFI_RECOVERY);
                    flush();
                }
            }
            if (t==last) assert(ready && s.ready && d.streak_seconds==(extra ? 1 : previous+1));
            assert(!task);
        }
    }
    synced_time=base;
    plan_present=false;
    notification_monitor_init(1);
    puts("Wi-Fi grace verified end to end with 10 stationary CSI frames/s and real 30-second recovery.");
}

static void reuse_tests(void)
{
    telegram_destination_t dest = stored;
    telegram_reuse_reset();
    unsigned clients_before = http_clients, cleaned_before = http_cleaned;
    fixture("getMe", "{\"ok\":true,\"result\":{\"is_bot\":true,\"username\":\"MimamoriTestBot\"}}", NULL, 200);
    fixture("getWebhookInfo", "{\"ok\":true,\"result\":{\"url\":\"\"}}", NULL, 200);
    assert(!telegram_verify_bot(&dest));
    telegram_reuse_t stats;
    telegram_reuse_stats(&stats);
    assert(stats.attempts == 2);
#if CONFIG_CSI_LIVE_TELEGRAM_REUSE
    assert(stats.reused == 1 && stats.discarded == 0);
    assert(http_clients == clients_before + 1 && http_cleaned == cleaned_before);
    assert(!client.user_data); // the request-local response pointer is detached
    assert(mock_post_field && !mock_post_field[0] && mock_content_type);
#else
    assert(stats.reused == 0 && stats.discarded == 2);
    assert(http_clients == clients_before + 2 && http_cleaned == cleaned_before + 2);
#endif
    telegram_reuse_end_cycle();
    assert(http_cleaned == http_clients);        // released, no socket kept
    // A different Bot token must start its own client: no connection or
    // credential from the previous Bot is reused.
    telegram_destination_t other = dest;
    snprintf(other.token, sizeof(other.token), "4321:second_token");
    unsigned opened = http_clients;
    fixture("getMe", "{\"ok\":true,\"result\":{\"is_bot\":true,\"username\":\"OtherBot\"}}", NULL, 200);
    fixture("getWebhookInfo", "{\"ok\":true,\"result\":{\"url\":\"\"}}", NULL, 200);
    assert(!telegram_verify_bot(&other));
    telegram_reuse_stats(&stats);
    assert(stats.attempts == 4);
#if CONFIG_CSI_LIVE_TELEGRAM_REUSE
    assert(stats.reused == 2 && http_clients == opened + 1);
    // Change tokens while a handle is still open, not just after end_cycle.
    cJSON *result = NULL;
    fixture("getMe", "{\"ok\":true,\"result\":true}", NULL, 200);
    assert(!telegram_call(dest.token, "getMe", "{}", &result)); cJSON_Delete(result);
    assert(http_clients == opened + 2 && http_cleaned == http_clients - 1);
#else
    assert(stats.reused == 0 && http_clients == opened + 2);
#endif
    telegram_reuse_end_cycle();
    // A body that was not read to the end must close the connection instead of
    // being reused for the next request.
    http_truncated = true;
    unsigned reopened = http_clients;
    fixture("getMe", "{\"ok\":true,\"result\":{\"is_bot\":true,\"username\":\"MimamoriTestBot\"}}", NULL, 200);
    assert(!strcmp(telegram_verify_bot(&dest), "response"));
    telegram_reuse_stats(&stats);
    assert(stats.discarded >= 1);
    assert(http_clients == reopened + 1 && http_cleaned == http_clients);
    http_truncated = false;

    // No automatic retry: a send may have reached Telegram before the
    // connection failed. The caller receives the error exactly once.
    unsigned performed = http_performed;
    http_fail_next = true;
    fixture("sendMessage", "{}", NULL, 200);
    assert(!strcmp(telegram_send_text(&dest, "fixture"), "network"));
    assert(http_performed == performed + 1 && http_cleaned == http_clients);
#if CONFIG_CSI_LIVE_TELEGRAM_REUSE
    cJSON *reply = NULL;
    fixture("getMe", "{\"ok\":true,\"result\":true}", NULL, 200);
    assert(!telegram_call(dest.token, "getMe", "{}", &reply)); cJSON_Delete(reply);
    // Failed URL reassignment must discard the old handle before starting
    // the next request; this is safe because perform has not been called yet.
    http_url_fail_next = true; reply = NULL;
    fixture("getMe", "{\"ok\":true,\"result\":true}", NULL, 200);
    assert(!telegram_call(dest.token, "getMe", "{}", &reply)); cJSON_Delete(reply);
    // Four calls per client is a ceiling, even within a busy worker cycle.
    unsigned before_budget = http_clients;
    for (unsigned i = 0; i < 4; ++i) {
        reply = NULL; fixture("getMe", "{\"ok\":true,\"result\":true}", NULL, 200);
        assert(!telegram_call(dest.token, "getMe", "{}", &reply)); cJSON_Delete(reply);
    }
    assert(http_clients == before_budget + 1);
#endif
    telegram_reuse_end_cycle();
    assert(http_cleaned == http_clients && read_index == write_index);
    telegram_reuse_reset();
    puts("Telegram connection reuse verified: one client for back-to-back bot requests, released at the end of the worker cycle and never reused across Bot tokens.");
}

static int log_update_id = 3000;

static void log_command(const char *text, int user, int chat)
{
    char *message = message_update(++log_update_id, text, user, chat, 0);
    update_fixture(message);
    free(message);
}

static void log_menu_sync(telegram_destination_t *dest, bool settings)
{
    // Only setMyCommands is needed when sharing changes. No chat message.
    fixture("getUpdates", "{\"ok\":true,\"result\":[]}", NULL, 200);
    commands_fixture();
    poll(dest);
    assert(strstr(last_commands, "\"command\":\"status\""));
    assert((strstr(last_commands, "\"command\":\"settings\"") != NULL) == settings);
    assert(!strstr(last_commands, "\"command\":\"log\""));
}

static void log_click(void)
{
    char *update = callback_update(++log_update_id, "log", 2, NULL, 0);
    update_fixture(update);
    free(update);
    fixture("answerCallbackQuery", "{\"ok\":true,\"result\":true}", NULL, 200);
}

static void log_document(void)
{
    fixture("sendDocument", "{\"ok\":true,\"result\":{\"document\":{\"file_id\":\"csv\"}}}", NULL, 200);
}

static void check_document(telegram_destination_t *dest, const char *command, int minutes, const char *start)
{
    if (command) log_command(command, 2, 2);
    else log_click();
    log_document();
    poll(dest);
    assert(uploaded == upload_length && strstr(upload, "name=\"chat_id\"\r\n\r\n2\r\n"));
    assert(strstr(upload, "filename=\"mamorimi-2024-01-01T12-00-17Z.csv\""));
    assert(strstr(upload, start) && strstr(upload, "2024-01-01 21:00:17"));
    char counts[128];
    snprintf(counts, sizeof(counts), "横切り %d回・動き %d回・呼吸の候補 %d回", minutes, minutes/2, minutes/3);
    assert(strstr(upload, counts));
    const char *csv = strstr(upload, debug_csv_header);
    const char *content_type = "Content-Type: text/csv; charset=utf-8\r\n\r\n";
    const char *mime = strstr(upload, content_type);
    assert(mime && mime + strlen(content_type) == csv);
    csv += strlen(debug_csv_header);
    debug_export_t view;
    assert(debug_log_snapshot(test_log, &view));
    for (int64_t i = view.last_minute + 1 - minutes; i <= view.last_minute; ++i) {
        debug_minute_t row;
        char line[DEBUG_CSV_LINE];
        assert(debug_log_read(test_log, &view, i, &row));
        int n = debug_csv_row(&view, i, &row, 1704067200, line, sizeof(line));
        assert(n > 0 && !strncmp(csv, line, n));
        csv += n;
    }
    assert(!strcmp(csv, "\r\n------mamorimi-debug-csv--\r\n"));
}

static void check_log_menu(telegram_destination_t *dest, uint32_t revision)
{
    // The paired owner may fetch a log without permission to edit settings.
    log_command("/settings", 3, 2); poll(dest);
    log_command("/settings", 2, 2); send_fixture(); poll(dest);
    assert(strstr(last_message, "デバッグログを取得") && strstr(last_message, "12時間"));
    assert(!strstr(last_message, ":rules") && !strstr(last_message, ":travel") && !strstr(last_message, ":limits"));
    char *other = callback_update(++log_update_id, "log", 3, NULL, 0);
    update_fixture(other); free(other); poll(dest);
    check_document(dest, NULL, 720, "2024-01-01 09:01:00");

    // The button belongs to this permission, even across an off/on in one second.
    assert(debug_log_share(test_log, 42, 0, 0));
    assert(debug_log_share(test_log, 42, revision, synced_time));
    log_click(); send_fixture(); poll(dest);
    assert(strstr(last_message, "期限切れ"));

    log_command("/settings", 2, 2); send_fixture(); poll(dest);
    char *edit = callback_update(++log_update_id, "log", 2, NULL, 0);
    char *action = strstr(edit, ":log");
    assert(action);
    memcpy(action, ":all", 4);
    update_fixture(edit); free(edit);
    fixture("answerCallbackQuery", "{\"ok\":true,\"result\":true}", NULL, 200);
    send_fixture(); poll(dest);
    assert(strstr(last_message, "期限切れ") && !strstr(last_message, "inline_keyboard"));

    log_command("/settings", 2, 2); send_fixture(); poll(dest);
    assert(debug_log_share(test_log, 42, 0, 0));
    log_menu_sync(dest, false);
    log_click(); send_fixture(); poll(dest);
    assert(strstr(last_message, "許可"));
    log_command("/settings", 2, 2); poll(dest);

    // The settings entry stays when editing is permitted, with no log button.
    assert(telegram_remote_control(dest, "enable") == ESP_OK);
    fixture("getUpdates", "{\"ok\":true,\"result\":[]}", NULL, 200);
    entry_fixture(true); poll(dest); assert_entry(true, 2);
    click(dest, ++log_update_id, "settings");
    assert(strstr(last_message, ":rules") && !strstr(last_message, ":log"));
    assert(debug_log_share(test_log, 42, revision, synced_time));
    log_command("/settings", 2, 2); send_fixture(); poll(dest);
    assert(strstr(last_message, ":rules") && strstr(last_message, ":log"));
    check_document(dest, NULL, 720, "2024-01-01 09:01:00");

    assert(telegram_remote_control(dest, "disable") == ESP_OK);
    fixture("getUpdates", "{\"ok\":true,\"result\":[]}", NULL, 200);
    entry_fixture(true); poll(dest); assert_entry(true, 2);
    click(dest, ++log_update_id, "settings");
    assert(!strstr(last_message, ":rules") && strstr(last_message, ":log"));
}

static void telegram_log_tests(void)
{
    read_index = write_index = 0;
    remote_present = language_present = false;
    now = INT64_C(43217) * 1000000;
    synced_time = 1704067200 + 43217;
    synchronized = true;
    stored = (telegram_destination_t){.chat="2", .user="2", .kind="private", .bot="MimamoriTestBot"};
    strcpy(stored.token, token);
    storage_ready = true;
    telegram_settings_init(1);
    clock_callback(NULL);
    assert(telegram_remote_init(1)==ESP_OK);
    telegram_destination_t dest;
    assert(telegram_destination_get(&dest));
    assert(!telegram_remote_enabled(&dest));
    uint32_t revision = telegram_private_revision(&dest);
    assert(revision);
    fixture("getUpdates", "{\"ok\":true,\"result\":[]}", NULL, 200);
    entry_fixture(true);
    poll(&dest);
    assert_entry(false, 2);
    log_command("/settings", 2, 2); poll(&dest);
    log_command("/log", 2, 2);
    send_fixture();
    poll(&dest);
    assert(strstr(last_message, "デバッグログ"));
    test_log = debug_log_create(0, 42);
    assert(test_log && !debug_log_status(test_log).telegram_revision);
    for (int second=1; second<=43217; ++second) {
        int minute = (second-1)/60;
        bool event = second%60 == 1;
        measurement_snapshot_t sample = {
            .second=second, .threshold_revision=1, .counts.accepted=10,
            .detection={.walk=112, .motion=67, .breath=100},
            .signals={.walk=event ? SIGNAL_DETECTED : SIGNAL_QUIET,
                      .motion=event && minute%2==0 ? SIGNAL_DETECTED : SIGNAL_QUIET,
                      .breath=event && minute%3==0 ? SIGNAL_DETECTED : SIGNAL_QUIET},
        };
        debug_log_record(test_log, &sample, (thresholds_t){.walk=110,.motion=120,.breath=150}, 90000, (idle_diagnostics_t){0});
    }
    log_command("/log", 2, 2);
    send_fixture();
    poll(&dest);
    assert(strstr(last_message, "許可"));
    assert(!debug_log_share(test_log, 41, revision, synced_time));
    assert(debug_log_share(test_log, 42, revision, synced_time));
    assert(!debug_log_allowed(test_log, &(debug_telegram_request_t){
        .revision=revision+1, .requested=synced_time, .grant=debug_log_grant(test_log,revision)}));
    log_menu_sync(&dest, true);
    --synced_time;
    log_command("/log", 2, 2);
    ++synced_time;
    send_fixture();
    poll(&dest);
    assert(strstr(last_message, "許可"));
    log_command("/log", 3, 2); poll(&dest);
    log_command("/log", 2, -10); poll(&dest);
    log_command("/log@AnotherBot", 2, 2); poll(&dest);
    telegram_destination_t group = dest;
    strcpy(group.kind, "group");
    strcpy(group.chat, "-10");
    assert(!telegram_private_revision(&group));
    log_command("/log", 2, -10); poll(&group);
    log_command("/settings", 2, -10); poll(&group);
    check_log_menu(&dest, revision);
    const char *invalid[] = {"/log 0", "/log 13", "/log 1 extra", "/log -1"};
    for (int i=0; i<4; ++i) {
        log_command(invalid[i], 2, 2); send_fixture(); poll(&dest);
        assert(strstr(last_message, "/log 12"));
    }
    check_document(&dest, "/log", 720, "2024-01-01 09:01:00");
    check_document(&dest, " /log@MimamoriTestBot 6 ", 360, "2024-01-01 15:01:00");
    check_document(&dest, "/log 1", 60, "2024-01-01 20:01:00");
    log_command("/log 1", 2, 2);
    fixture("sendDocument", "{\"ok\":true,\"result\":{}}", NULL, 200);
    send_fixture();
    poll(&dest);
    assert(strstr(last_message, "CSV送信を確認できません"));
    log_command("/log", 2, 2);
    fixture("sendDocument", "{\"ok\":false,\"parameters\":{\"retry_after\":37}}", NULL, 429);
    const char *error = telegram_remote_poll(&dest);
    assert(error && !strcmp(error, "rate") && telegram_retry_after() == 37 && read_index == write_index);
    fail_write = true;
    log_command("/log", 2, 2); log_document(); send_fixture(); poll(&dest);
    assert(uploaded < upload_length && strstr(last_message, "CSV送信を確認できません"));
    fail_write = false;
    revoke_on_write = true;
    log_command("/log", 2, 2); log_document(); send_fixture(); commands_fixture(); poll(&dest);
    assert(uploaded < upload_length && !debug_log_status(test_log).telegram_revision);
    revoke_on_write = false;
    assert(debug_log_status(test_log).minutes == 720);
    assert(debug_log_share(test_log, 42, revision, synced_time));
    log_menu_sync(&dest, true);
    check_document(&dest, "/log 12", 720, "2024-01-01 09:01:00");
    log_command("/settings", 2, 2); send_fixture(); poll(&dest);
    debug_log_destroy(test_log);
    test_log = debug_log_create(43200, 43);
    assert(!debug_log_status(test_log).telegram_revision);
    assert(debug_log_share(test_log, 43, revision, synced_time));
    measurement_snapshot_t sample = {.second=43217, .threshold_revision=1};
    debug_log_record(test_log, &sample, (thresholds_t){.walk=110,.motion=120,.breath=150}, 90000, (idle_diagnostics_t){0});
    // An old keyboard cannot export a different recording.
    log_click(); send_fixture(); poll(&dest);
    assert(strstr(last_message, "期限切れ"));
    log_command("/log 6", 2, 2); log_document(); poll(&dest);
    assert(strstr(upload,"2024-01-01 21:00:00,43200,17,"));
    assert(telegram_remote_control(&dest, "remove 2") == ESP_OK);
    log_command("/log", 2, 2); commands_fixture(); poll(&dest);
    assert(!strstr(last_commands, "settings"));
    debug_log_destroy(test_log);
    test_log = NULL;
    telegram_reuse_end_cycle();
    assert(http_cleaned == http_clients && read_index == write_index);
    puts("Telegram CSV verified: Settings menu, owner opt-in, stale buttons, time range, rolling window, exact rows, partial writes, failure and revocation.");
}

int main(void)
{
    test_telegram_display();
    test_telegram_language();
    brief_display_tests();
    recent_history_tests();
    char begin[160];
    snprintf(begin, sizeof(begin), "begin %s", token);
    telegram_settings_init(1);
    assert(telegram_remote_init(1)==ESP_OK);
    assert(!telegram_clock_ready());
    clock_callback(NULL);
    assert(!telegram_configured());
    assert(telegram_settings_command("begin invalid") == ESP_ERR_INVALID_ARG);
    synchronized = false;
    assert(telegram_settings_command(begin) == ESP_OK);
    flush();
    check("\"status\":\"clock\"");
    synchronized = true;
    fixture("getMe", "{\"ok\":false}", NULL, 401);
    assert(telegram_settings_command(begin) == ESP_OK);
    flush();
    check("\"status\":\"token\"");
    verified_bot("{\"ok\":true,\"result\":{\"url\":\"https://example.invalid/endpoint\"}}");
    assert(telegram_settings_command(begin) == ESP_OK);
    flush();
    check("\"status\":\"webhook\"");

    verified_bot("{\"ok\":true,\"result\":{\"url\":\"\"}}");
    assert(telegram_settings_command(begin) == ESP_OK);
    assert(telegram_settings_command("cancel") == ESP_ERR_INVALID_STATE);
    flush();
    check(nonce);
    assert(telegram_settings_command("confirm") == ESP_ERR_INVALID_STATE);
    const char *wrong = "{\"ok\":true,\"result\":[{\"update_id\":10,\"message\":{\"from\":{\"id\":2,\"is_bot\":false},\"chat\":{\"id\":2,\"type\":\"private\"},\"text\":\"/start old\"}}]}";
    const char *private_chat = "{\"ok\":true,\"result\":[{\"update_id\":11,\"message\":{\"from\":{\"id\":4294967361,\"is_bot\":false},\"chat\":{\"id\":4294967361,\"type\":\"private\"},\"text\":\"/start 09090909090909090909090909090909\"}}]}";
    fixture("getUpdates", wrong, "\"offset\":0", 200);
    fixture("getUpdates", private_chat, "\"offset\":11", 200);
    fixture("sendMessage", "{\"ok\":false}", "\"chat_id\":4294967361", 403);
    assert(telegram_settings_command("lookup") == ESP_OK);
    flush();
    check("\"phase\":\"found\"");
    assert(!telegram_configured());
    assert(telegram_settings_command("confirm") == ESP_ERR_INVALID_STATE);
    fixture("sendMessage", "{\"ok\":true,\"result\":{\"message_id\":1}}", "\"chat_id\":4294967361", 200);
    assert(telegram_settings_command("retry") == ESP_OK);
    flush();
    check("\"phase\":\"review\"");
    telegram_settings_tick(now/1000000,true);
    assert(!task); // The test recipient has not been confirmed yet.
    // First registration: no previous chat, so only the save happens.
    fail_commit = true;
    assert(telegram_settings_command("confirm") == ESP_OK);
    flush();
    assert(!telegram_configured());
    check("\"status\":\"storage\"");
    fail_commit = false;
    assert(telegram_settings_command("confirm") == ESP_OK);
    flush();
    check("\"savedChat\":\"4294967361\"");
    assert(telegram_configured() && !strcmp(stored.user, "4294967361"));
    fixture("getUpdates","{\"ok\":true,\"result\":[]}","\"offset\":-1",200);
    entry_fixture(true);
    telegram_settings_tick(now/1000000,true);flush();
    assert_entry(false,INT64_C(4294967361));
    assert(!remote_present); // Publishing the first button does not write an edit grant.

    verified_bot("{\"ok\":true,\"result\":{\"url\":\"\"}}");
    assert(telegram_settings_command("begin") == ESP_OK);
    flush();
    const char *group = "{\"ok\":true,\"result\":[{\"update_id\":12,\"message\":{\"from\":{\"id\":2,\"is_bot\":false},\"chat\":{\"id\":-1004294967361,\"type\":\"supergroup\"},\"text\":\"/start@MimamoriTestBot 09090909090909090909090909090909\"}}]}";
    fixture("getUpdates", group, "\"offset\":0", 200);
    fixture("sendMessage", "{\"ok\":true,\"result\":{\"message_id\":2}}", "\"chat_id\":-1004294967361", 200);
    assert(telegram_settings_command("lookup") == ESP_OK);
    flush();
    check("\"savedChat\":\"4294967361\"");
    check("\"chat\":\"-1004294967361\"");
    // Replacing the destination warns the old chat before saving the new one.
    fixture("sendMessage", "{\"ok\":true,\"result\":{\"message_id\":9}}", "通知先がこのチャットから変更", 200);
    assert(telegram_settings_command("confirm") == ESP_OK);
    flush();
    assert(!strcmp(stored.kind, "group"));
    check("\"savedChat\":\"-1004294967361\"");
    check("\"change\":{\"event\":\"completed\",\"result\":\"ok\"");
    fixture("sendMessage", "{\"ok\":true,\"result\":{\"message_id\":3}}", "\"chat_id\":-1004294967361", 200);
    assert(telegram_settings_command("test") == ESP_OK);
    flush();

    // A failed warning to the previous chat does not block the change, but the
    // result and the audit record both show the failure.
    verified_bot("{\"ok\":true,\"result\":{\"url\":\"\"}}");
    assert(telegram_settings_command("begin") == ESP_OK);
    flush();
    fixture("getUpdates", "{\"ok\":true,\"result\":[{\"update_id\":13,\"message\":{\"from\":{\"id\":2,\"is_bot\":false},\"chat\":{\"id\":2,\"type\":\"private\"},\"text\":\"/start 09090909090909090909090909090909\"}}]}", "\"offset\":0", 200);
    fixture("sendMessage", "{\"ok\":true,\"result\":{\"message_id\":4}}", "\"chat_id\":2", 200);
    assert(telegram_settings_command("lookup") == ESP_OK);
    flush();
    check("\"phase\":\"review\"");
    fixture("sendMessage", "{\"ok\":false}", "通知先がこのチャットから変更", 403);
    assert(telegram_settings_command("confirm") == ESP_OK);
    flush();
    check("\"status\":\"saved_preview_failed\"");
    check("\"change\":{\"event\":\"preview_failed\",\"result\":\"failed\"");
    check("\"savedChat\":\"2\"");
    assert(telegram_configured());

    // Restore the group destination so the remaining cases keep their original
    // starting point (this also re-checks a successful warning).
    verified_bot("{\"ok\":true,\"result\":{\"url\":\"\"}}");
    assert(telegram_settings_command("begin") == ESP_OK);
    flush();
    fixture("getUpdates", "{\"ok\":true,\"result\":[{\"update_id\":14,\"message\":{\"from\":{\"id\":2,\"is_bot\":false},\"chat\":{\"id\":-1004294967361,\"type\":\"supergroup\"},\"text\":\"/start@MimamoriTestBot 09090909090909090909090909090909\"}}]}", "\"offset\":0", 200);
    fixture("sendMessage", "{\"ok\":true,\"result\":{\"message_id\":5}}", "\"chat_id\":-1004294967361", 200);
    assert(telegram_settings_command("lookup") == ESP_OK);
    flush();
    fixture("sendMessage", "{\"ok\":true,\"result\":{\"message_id\":6}}", "通知先がこのチャットから変更", 200);
    assert(telegram_settings_command("confirm") == ESP_OK);
    flush();
    check("\"savedChat\":\"-1004294967361\"");

    // An expired pairing leaves the saved destination untouched.
    verified_bot("{\"ok\":true,\"result\":{\"url\":\"\"}}");
    assert(telegram_settings_command("begin") == ESP_OK);
    flush();
    now += 601 * INT64_C(1000000);
    assert(telegram_settings_command("lookup") == ESP_ERR_INVALID_STATE);
    check("\"status\":\"expired\"");
    check("\"savedChat\":\"-1004294967361\"");
    notification_monitor_init(1);
    char rule_status[640];
    notification_monitor_status(rule_status, sizeof(rule_status));
    assert(strstr(rule_status, "\"enabled\":0"));
    notification_monitor_tick(1, true, SIGNAL_DETECTED, SIGNAL_UNKNOWN,SIGNAL_UNKNOWN);
    assert(!task);
    detection_summary_t recorded;
    notification_history_get(1,&recorded);
    assert(recorded.count[0]==1 && recorded.count[1]==0 && recorded.count[2]==0 && recorded.complete==0);

    notification_config_t config = {.enabled=1, .walk_count=1, .all=1};
    assert(notification_monitor_save(&config) == ESP_OK);
    assert(rule_saved && saved_config.walk_count == 1);
    fixture("sendMessage", "{\"ok\":true,\"result\":{\"message_id\":4}}", "反応がありました", 200);
    notification_monitor_tick(2, true, SIGNAL_DETECTED, SIGNAL_UNKNOWN,SIGNAL_UNKNOWN);
    flush();
    notification_monitor_status(rule_status, sizeof(rule_status));
    assert(strstr(rule_status, "\"delivery\":\"accepted\""));
    assert(strstr(rule_status, "\"walkNow\":1"));
    notification_history_get(2,&recorded);
    assert(recorded.count[0]==1); // Enabling notifications does not recount an ongoing reaction.
    assert(!strstr(rule_status, token));
    assert(notification_monitor_save(&config) == ESP_OK);
    synced_time++;
    notification_monitor_tick(3, true, SIGNAL_QUIET, SIGNAL_UNKNOWN,SIGNAL_QUIET);
    synced_time++;
    notification_monitor_tick(4, true, SIGNAL_DETECTED, SIGNAL_UNKNOWN,SIGNAL_QUIET);
    assert(!task);
    notification_monitor_status(rule_status, sizeof(rule_status));
    assert(strstr(rule_status, "\"walkNow\":2"));
    notification_history_get(4,&recorded);
    assert(recorded.count[0]==2 && recorded.count[1]==0 && recorded.complete==0);

    config.enabled = 0;
    assert(notification_monitor_save(&config) == ESP_OK);
    notification_monitor_tick(5, true, SIGNAL_DETECTED, SIGNAL_DETECTED,SIGNAL_UNKNOWN);
    assert(!task);
    notification_history_get(5,&recorded);
    assert(recorded.count[0]==2 && recorded.count[2]==1 && recorded.count[1]==0 && recorded.complete==0);
    notification_monitor_tick(6,false,SIGNAL_QUIET,SIGNAL_QUIET,SIGNAL_DETECTED);
    notification_monitor_tick(7,true,SIGNAL_UNKNOWN,SIGNAL_UNKNOWN,SIGNAL_UNKNOWN);
    notification_monitor_tick(8,true,SIGNAL_DETECTED,SIGNAL_DETECTED,SIGNAL_UNKNOWN);
    notification_history_get(8,&recorded);
    assert(recorded.count[0]==2 && recorded.count[2]==1 && recorded.count[1]==0); // Missing data does not split or create events.

    assert(notification_travel_until() == 0);
    uint32_t until = synced_time + 90;
    synchronized = false;
    assert(notification_travel_save(until, false) == ESP_ERR_INVALID_STATE);
    synchronized = true;
    assert(notification_travel_save(synced_time, false) == ESP_ERR_INVALID_ARG);
    assert(notification_travel_save(until, false) == ESP_OK);
    assert(travel_saved && travel_stored[0] == until && !travel_stored[1]);
    assert(notification_travel_until() == until && !task);
    notification_monitor_tick(9,true,SIGNAL_QUIET,SIGNAL_QUIET,SIGNAL_DETECTED);
    notification_monitor_tick(10,true,SIGNAL_DETECTED,SIGNAL_DETECTED,SIGNAL_QUIET);
    notification_history_get(10,&recorded);
    assert(recorded.count[0]==3 && recorded.count[2]==2 && recorded.count[1]==1); // Travel mode does not pause the record.
    synchronized = false;
    assert(notification_travel_until() == until);
    synchronized = true;
    // Reload the persisted deadline, as after power is restored.
    notification_monitor_init(1);
    assert(notification_travel_until() == until);
    notification_history_get(10,&recorded);
    assert(!recorded.count[0] && !recorded.count[2] && !recorded.count[1] && !recorded.complete);
    fail_commit = true;
    assert(notification_travel_save(0, false) == ESP_FAIL);
    assert(notification_travel_until() == until);
    fail_commit = false;

    config = (notification_config_t){.enabled=1, .all=1, .quiet_minutes=1, .streak_minutes=1};
    assert(notification_monitor_save(&config) == ESP_OK);
    int64_t tick = now / 1000000;
    for (int i=0; i<90; ++i) {
        notification_monitor_tick(tick++, true, SIGNAL_QUIET, SIGNAL_QUIET,SIGNAL_UNKNOWN);
        assert(!task);
        synced_time++;
    }
    assert(notification_travel_until() == 0);
    for (int i=1; i<60; ++i) {
        notification_monitor_tick(tick++, true, SIGNAL_QUIET, SIGNAL_QUIET,SIGNAL_UNKNOWN);
        assert(!task);
        synced_time++;
    }
    assert(travel_stored[0] == 0);
    notification_monitor_status(rule_status, sizeof(rule_status));
    assert(strstr(rule_status, "\"streakNow\":59"));
    fixture("sendMessage", "{\"ok\":true}", "通知条件に該当", 200);
    notification_monitor_tick(tick++, true, SIGNAL_QUIET, SIGNAL_QUIET,SIGNAL_UNKNOWN);
    flush();
    assert(notification_travel_save(synced_time+300, false) == ESP_OK);
    assert(notification_travel_save(0, false) == ESP_OK);
    notification_monitor_status(rule_status, sizeof(rule_status));
    assert(strstr(rule_status, "\"streakNow\":0"));
    assert(!task);

    config.enabled = 0;
    assert(notification_monitor_save(&config) == ESP_OK);
    now = tick * INT64_C(1000000);
    until = synced_time + 60;
    assert(notification_travel_save(until, true) == ESP_OK);
    fixture("sendMessage", "{\"ok\":true}", "旅行モードを設定", 200);
    notification_monitor_tick(tick++, true, SIGNAL_UNKNOWN, SIGNAL_UNKNOWN,SIGNAL_UNKNOWN);
    flush();
    // Re-saving the same setting does not repeat the announcement.
    assert(notification_travel_save(until, true) == ESP_OK);
    notification_monitor_tick(tick++, true, SIGNAL_UNKNOWN, SIGNAL_UNKNOWN,SIGNAL_UNKNOWN);
    assert(!task);
    synced_time = until;
    fixture("sendMessage", "{\"ok\":true}", "旅行モードが終了", 200);
    notification_monitor_tick(tick++, true, SIGNAL_UNKNOWN, SIGNAL_UNKNOWN,SIGNAL_UNKNOWN);
    flush();
    notification_monitor_tick(tick++, true, SIGNAL_UNKNOWN, SIGNAL_UNKNOWN,SIGNAL_UNKNOWN);
    assert(!task && !notification_travel_until());

    now = tick * INT64_C(1000000);
    assert(notification_travel_save(until+120, true) == ESP_OK);
    notification_monitor_tick(tick++, false, SIGNAL_UNKNOWN, SIGNAL_UNKNOWN,SIGNAL_UNKNOWN);
    assert(!task);
    assert(notification_travel_save(0, false) == ESP_OK);
    fixture("sendMessage", "{\"ok\":true}", "旅行モードが終了", 200);
    notification_monitor_tick(tick++, true, SIGNAL_UNKNOWN, SIGNAL_UNKNOWN,SIGNAL_UNKNOWN);
    flush();
    assert(!notification_travel_until());

    assert(threshold_settings_init(1)==ESP_OK);
    assert(telegram_remote_init(1)==ESP_OK);
    telegram_destination_t dest;assert(telegram_destination_get(&dest));
    assert(!telegram_remote_enabled(&dest));
    // An interrupted first poll must retain the startup cutoff and pending entry menu.
    interrupt_poll("\"offset\":-1");
    fixture("getUpdates","{\"ok\":true,\"result\":[]}","\"offset\":-1",200);
    entry_fixture(false);poll(&dest); // Upgrade/reboot with a previously paired group.
    int64_t group_chat=INT64_C(-1004294967361);
    assert_entry(false,group_chat);
    char *first_status=callback_update(800,"status",2,NULL,0);
    interrupt_poll("\"offset\":0");
    update_fixture(first_status);free(first_status);
    fixtures[write_index-1].expected_field="\"offset\":0";
    header_waits=39; // One request can wait nearly ten seconds, then receive a real button press.
    fixture("answerCallbackQuery","{\"ok\":true,\"result\":true}",NULL,200);
    send_fixture();poll(&dest);
    assert_brief_response(); // The default shows the activity summary and the current rules.
    // Once the response is arriving, finish the authorized command exactly once,
    // then deliver the waiting notification on a fresh connection.
    now+=2000000;
    update_fixture(message_update(801,"/status",2,group_chat,0));
    send_fixture();
    send_fixture();
    fixtures[write_index-1].expected_field="priority notification";
    after_headers=queue_during_poll;
    telegram_settings_tick(now/1000000,true);flush();
    assert(!after_headers && telegram_notification_receipt(priority_ticket).state==TG_RECEIPT_ACCEPTED);
    update_fixture(message_update(802,"/settings",2,group_chat,0));
    fixtures[write_index-1].expected_field="\"offset\":802";
    poll(&dest);
    update_fixture(message_update(803,"/request",123,group_chat,0));poll(&dest);
    update_fixture(message_update(804,"/status",123,group_chat,0));poll(&dest);
    update_fixture(message_update(805,"/status",2,99,0));poll(&dest);
    assert(!remote_present);
    assert(telegram_remote_control(&dest,"display detail")==ESP_OK);
    char remote_status[640];telegram_remote_status(&dest,remote_status,sizeof(remote_status));
    assert(strstr(remote_status,"\"enabled\":false"));
    assert(telegram_remote_control(&dest,"enable")==ESP_OK);assert(remote_present);
    assert(telegram_remote_enabled(&dest));vary_random=true;
    char *backlog=message_update(1000,"/settings",2,-1004294967361LL,0);
    cJSON *backlog_root=cJSON_Parse(backlog);
    cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(backlog_root,"message"),"date"),synced_time-10);
    char *backlog_json=cJSON_PrintUnformatted(backlog_root);update_fixture(backlog_json);entry_fixture(false);poll(&dest);
    cJSON_Delete(backlog_root);free(backlog);free(backlog_json);

    assert_entry(true,group_chat);
    char *entry_message=strdup(last_message);unsigned entry_id=message_id;
    char *home=callback_update(1001,"status",2,NULL,(int)entry_id);
    update_fixture(home);free(home);
    fixture("answerCallbackQuery","{\"ok\":true,\"result\":true}",NULL,200);send_fixture();poll(&dest);
    const char *empty_history="📊 検知の記録（直近6時間）\n横切り：計測不足\n動き：計測不足\n呼吸の候補：計測不足";
    assert_sent_section(empty_history);
    free(last_message);last_message=strdup(entry_message);
    home=callback_update(1002,"settings",2,NULL,(int)entry_id);update_fixture(home);free(home);
    fixture("answerCallbackQuery","{\"ok\":true,\"result\":true}",NULL,200);send_fixture();poll(&dest);
    click(&dest,1003,"limits");click(&dest,1004,"walk_limit");
    cJSON *prompt_message=cJSON_Parse(last_message);
    const cJSON *entity=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(prompt_message,"entities"),0);
    assert(telegram_id(cJSON_GetObjectItemCaseSensitive(entity,"user"),"id")==2);
    assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entity,"type")),"text_mention"));
    cJSON_Delete(prompt_message);
    update_fixture(message_update(1005,"123",2,-1004294967361LL,(int)message_id));send_fixture();poll(&dest);
    click(&dest,1006,"confirm");click(&dest,1007,"apply");
    // The navigation buttons remain usable after a normal settings session expires.
    now+=301*INT64_C(1000000);
    free(last_message);last_message=strdup(entry_message);
    home=callback_update(1008,"settings",2,NULL,(int)entry_id);update_fixture(home);free(home);
    fixture("answerCallbackQuery","{\"ok\":true,\"result\":true}",NULL,200);send_fixture();poll(&dest);
    update_fixture(message_update(1009,"/cancel",2,-1004294967361LL,0));send_fixture();poll(&dest);
    free(last_message);last_message=strdup(entry_message);
    home=callback_update(1010,"status",123,NULL,(int)entry_id);update_fixture(home);free(home);poll(&dest);
    free(entry_message);

    update_fixture(message_update(1101,"/status",123,-1004294967361LL,0));poll(&dest); // unauthorized
    update_fixture(message_update(1102,"/status",2,-99,0));poll(&dest); // wrong chat
    update_fixture(message_update(1103,"/request@MimamoriTestBot",123,-1004294967361LL,0));send_fixture();poll(&dest);
    telegram_remote_status(&dest,remote_status,sizeof(remote_status));assert(strstr(remote_status,"\"candidate\":\"123\""));
    assert(telegram_remote_control(&dest,"approve 123")==ESP_OK);
    update_fixture(message_update(1104," /Status \n",123,-1004294967361LL,0));send_fixture();poll(&dest); // a newly sent command survives receiver startup
    update_fixture(message_update(1105,"/status",123,-1004294967361LL,0));send_fixture();poll(&dest);
    assert_sent_section(empty_history);
    assert(telegram_remote_control(&dest,"remove 123")==ESP_OK);
    fixture("getUpdates","{\"ok\":true,\"result\":[]}",NULL,200);poll(&dest);
    update_fixture(message_update(1106,"/status",123,-1004294967361LL,0));poll(&dest);
    update_fixture(message_update(1107,"/settings",2,-1004294967361LL,0));send_fixture();poll(&dest);
    click(&dest,1108,"limits");click(&dest,1109,"walk_limit");
    unsigned prompt=message_id;
    update_fixture(message_update(1110,"123",2,-1004294967361LL,prompt-1));poll(&dest); // wrong reply target
    update_fixture(message_update(1111,"0",2,-1004294967361LL,prompt));send_fixture();send_fixture();poll(&dest);
    prompt=message_id;
    update_fixture(message_update(1112,"123",2,-1004294967361LL,prompt));send_fixture();poll(&dest);
    click(&dest,1113,"confirm");
    char *applied=callback_update(1114,"apply",2,NULL,0);update_fixture(applied);
    fixture("answerCallbackQuery","{\"ok\":true,\"result\":true}",NULL,200);send_fixture();poll(&dest);
    thresholds_t limits;uint32_t rev=threshold_settings_get(&limits);assert(limits.walk==123);
    update_fixture(applied);fixture("answerCallbackQuery","{\"ok\":true,\"result\":true}",NULL,200);send_fixture();
    // Duplicate update IDs are rejected before callback handling.
    const char *duplicate=telegram_remote_poll(&dest);assert(duplicate && !strcmp(duplicate,"response"));
    read_index=write_index;assert(threshold_settings_get(&limits)==rev);free(applied);
    update_fixture(message_update(1115,"/settings",2,-1004294967361LL,0));send_fixture();poll(&dest);
    click(&dest,1116,"limits");click(&dest,1117,"confirm");
    limits.walk=321;assert(threshold_settings_save(limits,rev)==ESP_OK);
    click(&dest,1118,"apply");assert(strstr(last_message,"状態が変わりました"));threshold_settings_get(&limits);assert(limits.walk==321);
    update_fixture(message_update(1119,"/settings",2,-1004294967361LL,0));send_fixture();poll(&dest);
    click(&dest,1120,"travel");click(&dest,1121,"date");prompt=message_id;
    update_fixture(message_update(1122,"2027-02-29 18:00",2,-1004294967361LL,prompt));send_fixture();send_fixture();poll(&dest);
    prompt=message_id;
    update_fixture(message_update(1123,"2030-12-04 18:00",2,-1004294967361LL,prompt));send_fixture();poll(&dest);
    click(&dest,1124,"confirm");click(&dest,1125,"apply");assert(notification_travel_until()>synced_time);
    update_fixture(message_update(1126,"/settings",2,-1004294967361LL,0));send_fixture();poll(&dest);
    click(&dest,1127,"rules");
    assert(strstr(last_message,"以前の通知設定を使用中") && !strstr(last_message,":apply"));
    click(&dest,1128,"convert"); click(&dest,1129,"hit"); click(&dest,1130,"schedule"); click(&dest,1131,"hours"); prompt=message_id;
    update_fixture(message_update(1132,"22:00 07:00",2,group_chat,prompt));send_fixture();poll(&dest);
    click(&dest,1133,"confirm");
    assert(!plan_present && strstr(last_message,"合計と組み合わせ"));
    click(&dest,1134,"apply");
    assert(plan_present && saved_plan.hit.start==1320 && saved_plan.hit.end==420 && !saved_plan.idle.start);
    telegram_destination_t other=dest;strcpy(other.chat,"-1234");assert(!telegram_remote_enabled(&other));

    // Oversized updates are skipped without trusting keys inside user text.
    for(int id=1135;id<=1136;id++) {
        char *large=malloc(26000);assert(large);memset(large,'x',25999);large[25999]=0;
        cJSON *root=cJSON_CreateObject(),*m=cJSON_CreateObject();
        if(id==1135)cJSON_AddNumberToObject(root,"update_id",id);
        cJSON_AddItemToObject(root,"message",m);cJSON_AddStringToObject(m,"text",large);
        if(id==1136)cJSON_AddNumberToObject(root,"update_id",id);
        char *json=cJSON_PrintUnformatted(root);update_fixture(json);free(json);free(large);cJSON_Delete(root);poll(&dest);
    }
    // Old commands and stale confirmation buttons cannot make changes.
    char *old=message_update(1137,"/settings",2,-1004294967361LL,0);
    cJSON *old_root=cJSON_Parse(old);cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(old_root,"message"),"date"),synced_time-601);
    char *old_json=cJSON_PrintUnformatted(old_root);update_fixture(old_json);poll(&dest);cJSON_Delete(old_root);free(old);free(old_json);
    update_fixture(message_update(1138,"/settings",2,-1004294967361LL,0));send_fixture();poll(&dest);
    click(&dest,1139,"limits");click(&dest,1140,"confirm");
    now+=301*INT64_C(1000000);
    click(&dest,1141,"apply");assert(strstr(last_message,"期限切れ"));
    // The update cursor also survives interruption after real commands have been processed.
    interrupt_poll("\"offset\":1142");
    fixture("getUpdates","{\"ok\":true,\"result\":[]}","\"offset\":1142",200);
    header_waits=40;
    unsigned poll_count=http_performed;
    poll(&dest);
    assert(http_performed==poll_count+1 && http_level==ESP_LOG_INFO);
    // A notification arriving before the worker even starts skips the poll entirely.
    now+=2000000;
    send_fixture();
    telegram_settings_tick(now/1000000,true);assert(task);
    assert(telegram_send_notification(telegram_destination_revision(),"fixture notification")==ESP_OK);
    flush();
    assert(strstr(last_message,"fixture notification") && !telegram_poll_interrupted());
    assert(telegram_notification_receipt(priority_ticket).state==TG_RECEIPT_ACCEPTED);
    // A permanently silent endpoint is still bounded, and a dashboard test can preempt a new poll.
    fixture("getUpdates","",NULL,200);
    header_waits=100;
    assert(!strcmp(telegram_remote_poll(&dest),"network"));
    assert(header_waits==44 && http_level==ESP_LOG_INFO);
    header_waits=0;
    now+=2000000;
    send_fixture();
    telegram_settings_tick(now/1000000,true);assert(task);
    assert(telegram_settings_command("test")==ESP_OK);
    flush();
    check("\"status\":\"sent\"");
    // The sender keeps its own failure receipt and retry time after a handoff.
    now+=2000000;
    fixture("getUpdates","",NULL,200);
    fixture("sendMessage","{\"ok\":false,\"parameters\":{\"retry_after\":90}}","priority notification",429);
    during_wait=queue_during_poll;
    header_waits=1;
    telegram_settings_tick(now/1000000,true);flush();
    telegram_receipt_t failed_receipt=telegram_notification_receipt(priority_ticket);
    assert(failed_receipt.state==TG_RECEIPT_FAILED && !strcmp(failed_receipt.error,"rate"));
    assert(failed_receipt.retry_at==now/1000000+90);
    puts("Telegram priority verified: ten-second polls, interruption, cursor and startup recovery, in-flight commands, single delivery and failure receipts.");
    // Telegram-provided retry delays are parsed from errors.
    fixture("getUpdates","{\"ok\":false,\"parameters\":{\"retry_after\":120}}",NULL,429);
    assert(!strcmp(telegram_remote_poll(&dest),"rate"));assert(telegram_retry_after()==120);

    // Abandoned pairing expires without requiring the dashboard to be open.
    verified_bot("{\"ok\":true,\"result\":{\"url\":\"\"}}");
    assert(telegram_settings_command("begin")==ESP_OK);flush();
    now+=601*INT64_C(1000000);
    fixture("getUpdates","{\"ok\":true,\"result\":[]}",NULL,200);
    telegram_settings_tick(now/1000000,true);assert(task);flush();

    // Another permitted family member cannot apply the current operator's draft.
    update_fixture(message_update(1142,"/request@MimamoriTestBot",123,-1004294967361LL,0));send_fixture();poll(&dest);
    assert(telegram_remote_control(&dest,"approve 123")==ESP_OK);
    fixture("getUpdates","{\"ok\":true,\"result\":[]}",NULL,200);poll(&dest);
    update_fixture(message_update(1143,"/settings",2,-1004294967361LL,0));send_fixture();poll(&dest);
    click(&dest,1144,"limits");click(&dest,1145,"confirm");
    uint32_t before_revision=threshold_settings_get(&limits);
    char *other_operator=callback_update(1146,"apply",123,NULL,0);update_fixture(other_operator);free(other_operator);
    fixture("answerCallbackQuery","{\"ok\":true,\"result\":true}",NULL,200);send_fixture();poll(&dest);
    assert(threshold_settings_get(&limits)==before_revision);
    assert(strstr(last_message,"期限切れ"));
    update_fixture(message_update(1147,"/cancel",2,-1004294967361LL,0));send_fixture();poll(&dest);
    int update_id=1150;
    // Keep the two time choices separate, including the 72-hour all-day option.
    update_fixture(message_update(update_id++,"/settings",2,group_chat,0));send_fixture();poll(&dest);
    click(&dest,update_id++,"rules");click(&dest,update_id++,"idle");click(&dest,update_id++,"enabled");
    assert(strstr(last_message,":duration") && !strstr(last_message,":duration6") && !strstr(last_message,":select_walk"));
    click(&dest,update_id++,"duration");
    assert(strstr(last_message,":duration6") && strstr(last_message,":duration72"));
    click(&dest,update_id++,"duration24");click(&dest,update_id++,"schedule");click(&dest,update_id++,"hours");
    update_fixture(message_update(update_id++,"22:00 07:00",2,group_chat,message_id));send_fixture();poll(&dest);
    click(&dest,update_id++,"duration");click(&dest,update_id++,"streak");
    assert(strstr(last_message,"72:00") && strstr(last_message,"72時間"));
    update_fixture(message_update(update_id++,"72:01",2,group_chat,message_id));send_fixture();send_fixture();poll(&dest);
    assert(strstr(last_message,"72:00") && strstr(last_message,"force_reply"));
    update_fixture(message_update(update_id++,"72:00",2,group_chat,message_id));send_fixture();poll(&dest);
    assert(strstr(last_message,"72時間00分"));
    char *review=callback_update(update_id++,"confirm",2,NULL,0);update_fixture(review);free(review);
    fixture("answerCallbackQuery","{\"ok\":true,\"result\":true}",NULL,200);
    send_fixture();fixtures[write_index-1].expected_field="終日";send_fixture();poll(&dest);
    click(&dest,update_id++,"schedule");click(&dest,update_id++,"allday");
    click(&dest,update_id++,"pause"); click(&dest,update_id++,"exclude");
    update_fixture(message_update(update_id++,"02:00 03:00",2,group_chat,message_id));send_fixture();poll(&dest);
    click(&dest,update_id++,"confirm");
    assert(strstr(last_message,"07:30") && strstr(last_message,"10:30") && strstr(last_message,"＋3日"));
    click(&dest,update_id++,"apply");
    assert(saved_plan.minutes==4320 && saved_plan.idle.enabled && !saved_plan.idle.start && !saved_plan.idle.end);
    assert(saved_plan.idle.exclude_start==120 && saved_plan.idle.exclude_end==180);
    assert(saved_plan.hit.start==1320 && saved_plan.hit.end==420);
    update_fixture(message_update(update_id++,"/status",2,group_chat,0));send_fixture();poll(&dest);
    assert(strstr(last_message,"履歴は除外時間も含みます") && strstr(last_message,"72時間00分"));
    // A dashboard edit supersedes an unconfirmed Telegram draft, even if the menu is still open.
    update_fixture(message_update(update_id++,"/settings",2,group_chat,0));send_fixture();poll(&dest);
    click(&dest,update_id++,"rules");click(&dest,update_id++,"report");click(&dest,update_id++,"summary");
    click(&dest,update_id++,"back");click(&dest,update_id++,"confirm");
    notification_snapshot_t concurrent; bool announce;
    notification_plan_get(&concurrent,&until,&announce);
    concurrent.plan.walk=7;
    assert(notification_plan_save(&concurrent.plan,concurrent.revision,false)==ESP_OK);
    click(&dest,update_id++,"apply");
    assert(!saved_plan.summary && saved_plan.walk==7);
    update_fixture(message_update(update_id++,"/settings",2,group_chat,0));send_fixture();poll(&dest);
    click(&dest,update_id++,"rules");click(&dest,update_id++,"idle");click(&dest,update_id++,"duration");click(&dest,update_id++,"duration6");
    click(&dest,update_id++,"cancel");
    assert(saved_plan.minutes==4320);
    // Guided clock inputs, including a full-width start and a rejected end.
    update_fixture(message_update(update_id++,"/settings",2,group_chat,0));send_fixture();poll(&dest);
    click(&dest,update_id++,"rules");click(&dest,update_id++,"hit");
    click(&dest,update_id++,"schedule");click(&dest,update_id++,"hours");
    update_fixture(message_update(update_id++,"００：００",2,group_chat,message_id));send_fixture();poll(&dest);
    assert(strstr(last_message,"終了時刻") && !strstr(last_message,"入力範囲"));
    update_fixture(message_update(update_id++,"2360",2,group_chat,message_id));send_fixture();send_fixture();poll(&dest);
    assert(strstr(last_message,"終了時刻"));
    update_fixture(message_update(update_id++,"２２３０",2,group_chat,message_id));send_fixture();poll(&dest);
    assert(strstr(last_message,"22:30") && saved_plan.hit.start==1320);
    click(&dest,update_id++,"pause");click(&dest,update_id++,"exclude");
    update_fixture(message_update(update_id++,"0200",2,group_chat,message_id));send_fixture();poll(&dest);
    assert(strstr(last_message,"再開時刻"));
    update_fixture(message_update(update_id++,"3:00",2,group_chat,message_id));send_fixture();poll(&dest);
    assert(strstr(last_message,"02:00") && strstr(last_message,"03:00"));
    click(&dest,update_id++,"pause");click(&dest,update_id++,"no_pause");
    click(&dest,update_id++,"repeat");
    assert(strstr(last_message,":gap15") && strstr(last_message,":once") && !strstr(last_message,":duration6"));
    click(&dest,update_id++,"gap15"); assert(strstr(last_message,"15分"));
    click(&dest,update_id++,"repeat");click(&dest,update_id++,"once");
    assert(strstr(last_message,"時間帯ごとに1回"));
    click(&dest,update_id++,"repeat");click(&dest,update_id++,"repeat_time");
    update_fixture(message_update(update_id++,"4321",2,group_chat,message_id));send_fixture();send_fixture();poll(&dest);
    assert(strstr(last_message,"force_reply"));
    update_fixture(message_update(update_id++,"７",2,group_chat,message_id));send_fixture();poll(&dest);
    click(&dest,update_id++,"confirm");
    assert(strstr(last_message,"再通知 · 7分") && !saved_plan.repeat_minutes);
    click(&dest,update_id++,"apply");
    assert(saved_plan.repeat_minutes==7 && saved_plan.hit.start==0 && saved_plan.hit.end==1350);
    assert(!saved_plan.hit.exclude_start && !saved_plan.hit.exclude_end);
    update_fixture(message_update(update_id++,"/status",2,group_chat,0));send_fixture();poll(&dest);
    assert(strstr(last_message,"再通知 · 7分"));
    update_fixture(message_update(update_id++,"/settings",2,group_chat,0));send_fixture();poll(&dest);
    click(&dest,update_id++,"rules");click(&dest,update_id++,"idle");
    click(&dest,update_id++,"duration");click(&dest,update_id++,"streak");
    update_fixture(message_update(update_id++,"3",2,group_chat,message_id));send_fixture();poll(&dest);
    assert(strstr(last_message,"0時間03分"));
    click(&dest,update_id++,"duration");click(&dest,update_id++,"streak");
    update_fixture(message_update(update_id++,"１２時間",2,group_chat,message_id));send_fixture();poll(&dest);
    assert(strstr(last_message,"12時間00分"));
    click(&dest,update_id++,"cancel");
    assert(saved_plan.minutes==4320 && saved_plan.repeat_minutes==7);
    // New controls use the same authorized confirmation/apply path as existing settings.
    update_fixture(message_update(update_id++,"/settings",2,group_chat,0));send_fixture();poll(&dest);
    click(&dest,update_id++,"rules");click(&dest,update_id++,"hit");
    unsigned selected_before=saved_plan.hit.signals;
    assert(strstr(last_message,":signals") && !strstr(last_message,":select_motion"));
    click(&dest,update_id++,"signals");click(&dest,update_id++,"back");
    assert(strstr(last_message,":repeat"));
    click(&dest,update_id++,"signals");
    click(&dest,update_id++,"select_motion");click(&dest,update_id++,"confirm");click(&dest,update_id++,"apply");
    assert(saved_plan.hit.signals==(selected_before^DETECT_MOTION));
    assert(saved_plan.idle.exclude_start==120 && saved_plan.minutes==4320);
    update_fixture(message_update(update_id++,"/settings",2,-1004294967361LL,0));send_fixture();poll(&dest);
    click(&dest,update_id++,"limits");click(&dest,update_id++,"motion_limit");
    update_fixture(message_update(update_id++,"77",2,-1004294967361LL,message_id));send_fixture();poll(&dest);
    click(&dest,update_id++,"confirm");click(&dest,update_id++,"apply");
    threshold_settings_get(&limits);assert(limits.motion==77);
    assert(telegram_remote_control(&dest,"disable")==ESP_OK);assert(!telegram_remote_enabled(&dest));

    assert(telegram_remote_needs_service(&dest));
    fixture("getUpdates","{\"ok\":true,\"result\":[]}",NULL,200);
    entry_fixture(false);poll(&dest);
    assert_entry(false,group_chat);
    update_fixture(message_update(update_id++,"/status",2,group_chat,0));send_fixture();poll(&dest);
    update_fixture(message_update(update_id++,"/settings",2,group_chat,0));poll(&dest);
    telegram_destination_t private_dest=dest;strcpy(private_dest.kind,"private");strcpy(private_dest.chat,"2");
    assert(telegram_remote_control(&private_dest,"enable")==ESP_OK);
    fixture("getUpdates","{\"ok\":true,\"result\":[]}",NULL,200);entry_fixture(true);poll(&private_dest);
    assert(telegram_remote_control(&private_dest,"menu")==ESP_OK);
    fixture("getUpdates","{\"ok\":true,\"result\":[]}",NULL,200);entry_fixture(true);poll(&private_dest);
    char *old_settings_button=callback_update(update_id++,"settings",2,NULL,0);
    fixture("getUpdates","{\"ok\":true,\"result\":[]}",NULL,200);poll(&private_dest); // no resend on ordinary polls
    assert(telegram_remote_control(&private_dest,"disable")==ESP_OK);
    fixture("getUpdates","{\"ok\":true,\"result\":[]}",NULL,200);
    entry_fixture(true);poll(&private_dest);
    assert_entry(false,2);
    update_fixture(old_settings_button);free(old_settings_button);poll(&private_dest);
    assert(telegram_remote_control(&private_dest,"menu")==ESP_OK);
    fixture("getUpdates","{\"ok\":true,\"result\":[]}",NULL,200);
    fixture("setMyCommands","{\"ok\":false}",NULL,429);
    assert(!strcmp(telegram_remote_poll(&private_dest),"rate"));
    fixture("getUpdates","{\"ok\":true,\"result\":[]}",NULL,200);
    entry_fixture(true);poll(&private_dest);
    assert_entry(false,2);
    telegram_destination_t unpaired={0};
    assert(!telegram_remote_needs_service(&unpaired));
    assert(telegram_remote_control(&unpaired,"menu")==ESP_ERR_INVALID_STATE);
    // A reboot or reconfirming the same destination preserves an explicit grant.
    assert(telegram_remote_control(&private_dest,"enable")==ESP_OK);
    assert(telegram_remote_prepare_pairing(&private_dest,&private_dest)==ESP_OK);
    assert(telegram_remote_init(1)==ESP_OK && telegram_remote_enabled(&private_dest));
    // Switching back to a former recipient must not reactivate its old grant.
    assert(telegram_remote_prepare_pairing(&private_dest,&dest)==ESP_OK);
    fail_commit=true;
    assert(telegram_remote_prepare_pairing(&dest,&private_dest)!=ESP_OK);
    fail_commit=false;
    assert(telegram_remote_prepare_pairing(&dest,&private_dest)==ESP_OK);
    assert(telegram_remote_init(1)==ESP_OK && !telegram_remote_enabled(&private_dest));
    plan_present=false;
    notification_monitor_init(1);
    recovery_state_tests();
    recovery_counter_tests();
    recovery_bridge_tests();
    motion_selection_tests();
    continuous_inactivity_tests();
    selection_migration_tests();
    status_view_tests();
    automatic_notice_view_tests();
    notification_plan_bridge_tests();
    idle_recovery_tests();
    check_settings_revisions();
    check_alert_delivery();
    interruption_tests();
    wifi_measurement_tests();
    reuse_tests();
    telegram_log_tests();
    puts("Entry buttons verified: automatic publishing, native chat menus, private-chat menu button, permission checks, persistent navigation, callback-origin prompts, normal setting application, resend, disable and no polling spam.");
    puts("Remote settings verified: disabled defaults, identity-bound policy, family approval/revocation, prompt binding, limits, confirmation, duplicate rejection, concurrent-save protection, date validation, travel and notification rules.");
    puts("Travel bridge verified: stored deadline, unsynchronized clock, failed save, automatic and manual resume, opt-in status messages and duplicate suppression.");

    puts("Automatic notification bridge verified: default disabled, persistent settings, real rule-to-Telegram command, one match per window and no rearm on unchanged save.");
    puts("Telegram firmware logic verified: clock, invalid token, webhook, nonce, 64-bit chat IDs, retry, reception confirmation, storage failure, destination replacement, saved test and expiry.");
}
