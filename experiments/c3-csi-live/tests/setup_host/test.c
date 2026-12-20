#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "setup_network_state.h"

static unsigned char current[256],pending[256];
static size_t current_size,pending_size;
static unsigned char direct_record[256];
static size_t direct_size;
static bool direct_write;
static bool dirty,fail_set,fail_commit,fail_verify;
static unsigned commits,corrupt_after_commit;
int nvs_get_blob(int store,const char *key,void *value,size_t *size)
{
    (void)store;
    bool direct=!strcmp(key,"wifi_direct1");
    assert(direct || !strcmp(key,"wifi_cfg1"));
    size_t length=direct?direct_size:current_size;
    if(!length)return ESP_ERR_NVS_NOT_FOUND;
    if(*size<length){*size=length;return ESP_ERR_INVALID_SIZE;}
    memcpy(value,direct?direct_record:current,length);*size=length;
    if(fail_verify && commits>=corrupt_after_commit){((unsigned char *)value)[0]^=1;fail_verify=false;}
    return ESP_OK;
}
int nvs_set_blob(int store,const char *key,const void *value,size_t size)
{
    (void)store;direct_write=!strcmp(key,"wifi_direct1");assert(direct_write || !strcmp(key,"wifi_cfg1"));if(fail_set)return ESP_FAIL;
    assert(size<=sizeof(pending));memcpy(pending,value,size);pending_size=size;dirty=true;return ESP_OK;
}
int nvs_erase_key(int store,const char *key)
{
    (void)store;direct_write=!strcmp(key,"wifi_direct1");assert(direct_write || !strcmp(key,"wifi_cfg1"));pending_size=0;dirty=true;return ESP_OK;
}
int nvs_commit(int store)
{
    (void)store;if(fail_commit){fail_commit=false;return ESP_FAIL;}
    if(dirty){
        if(direct_write){memcpy(direct_record,pending,pending_size);direct_size=pending_size;}
        else{memcpy(current,pending,pending_size);current_size=pending_size;}
        dirty=false;++commits;
    }
    return ESP_OK;
}
static bool zero(const void *value,size_t size)
{
    const unsigned char *p=value;for(size_t i=0;i<size;++i)if(p[i])return false;return true;
}
static const char cookie[]="0123456789abcdef0123456789abcdef";
static const char csrf[]="123456789abcdef0123456789abcdef0";
static const char job[]="23456789abcdef0123456789abcdef01";
static const char newer[]="3456789abcdef0123456789abcdef012";
static wifi_credentials_t credentials={.ssid="FixtureWifi",.password="FixturePassword"};
static void parse(void)
{
    wifi_credentials_t value;bool saved,direct;
    const char *good="{\"ssid\":\"FixtureWifi\",\"password\":\"FixturePassword\"}";
    assert(!setup_parse_start(good,strlen(good),&value,&saved,&direct)&&!saved&&!direct);
    assert(!strcmp(value.password,credentials.password));
    const char *reuse="{\"useSaved\":true}";
    assert(!setup_parse_start(reuse,strlen(reuse),&value,&saved,&direct)&&saved&&!direct&&zero(&value,sizeof(value)));
    const char *peer="{\"ssid\":\"mamorimi-direct-abcdef\",\"password\":\"1234567890abcdef\",\"direct\":true}";
    assert(!setup_parse_start(peer,strlen(peer),&value,&saved,&direct)&&!saved&&direct);
    const char *invalid[]={"{}","[]","{\"useSaved\":false}","{\"useSaved\":true,\"ssid\":\"x\"}",
        "{\"ssid\":\"x\",\"password\":\"short\"}","{\"ssid\":\"x\",\"password\":\"12345678\",\"extra\":1}",
        "{\"ssid\":\"x\",\"ssid\":\"12345678\"}","{\"ssid\":\"x\\u0000hidden\",\"password\":\"12345678\"}",
        "{\"ssid\":{},\"password\":\"12345678\"}","{} {}","{\"password\":\"12345678\"}",
        "{\"ssid\":\"x\",\"password\":\"12345678\",\"useSaved\":true}",
        "{\"ssid\":\"FixtureWifi\",\"password\":\"12345678\",\"direct\":true}",
        "{\"ssid\":\"mamorimi-direct-abcdef\",\"password\":\"12345678\",\"direct\":false}"};
    for(unsigned i=0;i<sizeof(invalid)/sizeof(invalid[0]);++i){assert(setup_parse_start(invalid[i],strlen(invalid[i]),&value,&saved,&direct)==ESP_ERR_INVALID_ARG);assert(zero(&value,sizeof(value)));}
    char nested[512];memset(nested,'[',250);memset(nested+250,']',250);nested[500]=0;
    assert(setup_parse_start(nested,500,&value,&saved,&direct)==ESP_ERR_INVALID_ARG);
    char body[160];snprintf(body,sizeof(body),"{\"operationId\":\"%s\",\"revision\":2}",job);
    char id[33];uint32_t revision;
    assert(!setup_parse_operation(body,strlen(body),id,&revision,true)&&revision==2&&!strcmp(id,job));
    snprintf(body,sizeof(body),"{\"operationId\":\"%s\",\"revision\":1.5}",job);
    assert(setup_parse_operation(body,strlen(body),id,&revision,true)==ESP_ERR_INVALID_ARG);
    snprintf(body,sizeof(body),"{\"operationId\":\"%s\"}",job);
    assert(!setup_parse_operation(body,strlen(body),id,&revision,false));
    puts("Setup JSON verified: bounded flat objects, exact fields, duplicate/missing inputs, NUL escapes, nested input and operation revisions.");
}
static void lifecycle(void)
{
    setup_network_state_t state;setup_state_init(&state,10,true,cookie,csrf);
    assert(setup_state_remaining(&state,10)==900);
    char header[128];snprintf(header,sizeof(header),"other=x; mimamori_setup=%s; unused=y",cookie);
    assert(setup_state_session(&state,header,NULL,false,10));
    assert(setup_state_session(&state,header,csrf,true,10));
    assert(!setup_state_session(&state,NULL,csrf,true,10));assert(!setup_state_session(&state,header,cookie,true,10));
    assert(!setup_state_session(&state,"mimamori_setup=wrong",csrf,false,10));
    assert(!setup_state_start(&state,&credentials,false,job,20));uint32_t rev=state.revision;
    assert(setup_state_start(&state,&credentials,false,newer,21)==ESP_ERR_INVALID_STATE);
    assert(!setup_state_finish(&state,job,rev,21));
    setup_state_tick(&state,39,false);assert(state.phase==SETUP_CONNECTING);
    setup_state_tick(&state,40,true);assert(state.phase==SETUP_FAILED&&state.reason==SETUP_REASON_DHCP);
    assert(zero(state.candidate.password,sizeof(state.candidate.password))&&state.stop_pending);
    setup_state_ready(&state,rev,123);assert(state.phase==SETUP_FAILED);
    assert(!setup_state_start(&state,&credentials,false,newer,41));rev=state.revision;
    setup_state_ready(&state,rev-1,123);assert(state.phase==SETUP_CONNECTING);
    setup_state_ready(&state,rev,123);assert(state.phase==SETUP_READY);
    assert(!setup_state_finish(&state,job,rev,42));assert(!setup_state_finish(&state,newer,rev-1,42));
    assert(setup_state_finish(&state,newer,rev,42));
    setup_state_failed(&state,rev,SETUP_REASON_CONNECTION);assert(!setup_state_finish(&state,newer,rev,42));
    assert(!setup_state_start(&state,&credentials,true,job,43));rev=state.revision;
    assert(!setup_state_cancel(&state,job,44));assert(state.phase==SETUP_CANCELLED);
    assert(!setup_state_cancel(&state,job,45));assert(!setup_state_finish(&state,job,rev,45));
    assert(!setup_state_start(&state,&credentials,false,newer,46));rev=state.revision;
    setup_state_ready(&state,rev,123);setup_state_committed(&state,47);
    assert(state.committed&&state.switch_after==50&&zero(state.candidate.password,sizeof(state.candidate.password)));
    assert(setup_state_finish(&state,newer,rev,48));assert(setup_state_cancel(&state,newer,48)==ESP_ERR_INVALID_STATE);
    assert(setup_state_start(&state,&credentials,false,job,48)==ESP_ERR_INVALID_STATE);
    setup_state_clear(&state);assert(zero(&state,sizeof(state)));assert(!setup_state_remaining(&state,48));
    setup_state_init(&state,0,false,cookie,csrf);assert(setup_state_remaining(&state,0)==600);
    setup_state_tick(&state,599,false);assert(state.phase!=SETUP_EXPIRED);
    setup_state_tick(&state,600,false);assert(state.phase==SETUP_EXPIRED);
    assert(!setup_state_session(&state,header,csrf,true,600));
    assert(setup_state_start(&state,&credentials,false,job,600)==ESP_ERR_INVALID_STATE);
    setup_state_init(&state,0,true,cookie,csrf);
    setup_state_activity(&state,899);setup_state_activity(&state,1700);assert(setup_state_remaining(&state,1799)==1);
    assert(!setup_state_start(&state,&credentials,false,job,1799));rev=state.revision;setup_state_ready(&state,rev,123);
    assert(setup_state_finish(&state,job,rev,1797));assert(!setup_state_finish(&state,job,rev,1798));
    assert(!setup_state_finish(&state,job,rev,1799));setup_state_tick(&state,1800,false);assert(state.phase==SETUP_EXPIRED);
    uint8_t ap[]={192,168,4,1},home[]={192,168,1,50},mapped[]={0,0,0,0,0,0,0,0,0,0,255,255,192,168,4,1};
    assert(setup_ap_address(ap,4)&&setup_ap_address(mapped,16)&&!setup_ap_address(home,4));mapped[15]=2;assert(!setup_ap_address(mapped,16));
    puts("Setup state verified: one job, 20s DHCP/connection deadline, stale events/IDs/revisions, cancellation, saved-result reuse, secret cleanup, idle/hard expiry and AP addresses.");
}
static void persistence(void)
{
    wifi_config_t config;
    assert(wifi_settings_load(1,&config)==ESP_ERR_NOT_FOUND);
    wifi_credentials_t value=credentials;assert(!wifi_settings_save(1,&value));
    assert(!wifi_settings_load(1,&config));
    unsigned before=commits;assert(!wifi_settings_save(1,&value)&&commits==before);
    unsigned char original[256];size_t original_size=current_size;memcpy(original,current,current_size);
    snprintf(value.ssid,sizeof(value.ssid),"Replacement");
    fail_set=true;assert(wifi_settings_save(1,&value)!=ESP_OK);fail_set=false;
    assert(current_size==original_size&&!memcmp(current,original,original_size));
    fail_commit=true;assert(wifi_settings_save(1,&value)!=ESP_OK);
    assert(!memcmp(current,original,original_size));
    before=commits;fail_verify=true;corrupt_after_commit=commits+1;assert(wifi_settings_save(1,&value)!=ESP_OK);assert(commits>before&&!memcmp(current,original,original_size));
    assert(!wifi_settings_save(1,&value));assert(!wifi_settings_load(1,&config));
    assert(!memcmp(config.sta.ssid,"Replacement",11));
    memset(value.ssid,'s',32);value.ssid[32]=0;memset(value.password,'a',64);value.password[64]=0;assert(wifi_credentials_valid(&value));
    value.password[63]='z';assert(!wifi_credentials_valid(&value));value.password[63]=0;assert(wifi_credentials_valid(&value));
    value.ssid[32]='x';assert(!wifi_credentials_valid(&value));
    current_size=200;memset(current,0,current_size);
    assert(wifi_settings_load(1,&config)==ESP_ERR_INVALID_SIZE);
    assert(!wifi_settings_save(1,&credentials));assert(!wifi_settings_load(1,&config));
    current_size=0;
    assert(wifi_settings_load(1,&config)==ESP_ERR_NOT_FOUND);
    value=credentials;
    strcpy(value.ssid,"YOUR_SSID"); // A real SSID may use this spelling.
    assert(wifi_settings_save(1,&value)==ESP_OK && wifi_settings_load(1,&config)==ESP_OK);
    assert(strcmp((char *)config.sta.ssid,"YOUR_SSID")==0);
    puts("Wi-Fi storage verified: empty boot and QR-saved settings, full-size SSID/PSK, atomic record, failed write/commit/readback rollback and unchanged-save idempotency.");
}

static void direct_persistence(void)
{
    wifi_config_t config;
    wifi_direct_mode_t mode;
    assert(!wifi_direct_load(1,&mode,&config) && mode==WIFI_DIRECT_OFF);
    assert(!wifi_settings_save(1,&credentials));
    assert(!wifi_direct_save(1,WIFI_DIRECT_HOST,NULL));
    assert(!wifi_direct_load(1,&mode,&config) && mode==WIFI_DIRECT_HOST);
    const wifi_credentials_t peer={.ssid="mamorimi-direct-abcdef",.password="1234567890abcdef"};
    fail_commit=true;
    assert(wifi_direct_save(1,WIFI_DIRECT_SENSOR,&peer)!=ESP_OK);
    assert(!wifi_direct_load(1,&mode,&config) && mode==WIFI_DIRECT_HOST);
    assert(!wifi_direct_save(1,WIFI_DIRECT_SENSOR,&peer));
    assert(!wifi_direct_load(1,&mode,&config) && mode==WIFI_DIRECT_SENSOR);
    assert(!memcmp(config.sta.ssid,peer.ssid,strlen(peer.ssid)));
    fail_commit=true;
    assert(wifi_direct_save(1,WIFI_DIRECT_OFF,NULL)!=ESP_OK);
    assert(!wifi_direct_load(1,&mode,&config) && mode==WIFI_DIRECT_SENSOR);
    assert(!wifi_direct_save(1,WIFI_DIRECT_OFF,NULL));
    assert(!wifi_direct_load(1,&mode,&config) && mode==WIFI_DIRECT_OFF);
    assert(!wifi_settings_load(1,&config));
    assert(!memcmp(config.sta.ssid,credentials.ssid,strlen(credentials.ssid)));
    puts("Direct mode verified: host and sensor persistence, rollback, and saved home credentials.");
}
static void content_encoding(void)
{
    struct { const char *header; setup_encoding_t expected; } cases[] = {
        {"gzip, deflate, br", SETUP_ENCODING_GZIP}, {"br, GZip ; q=0.5", SETUP_ENCODING_GZIP},
        {"identity, gzip;q=0.5", SETUP_ENCODING_IDENTITY}, {"gzip;q=0, identity", SETUP_ENCODING_IDENTITY},
        {"gzip-custom", SETUP_ENCODING_IDENTITY}, {"x-gzip", SETUP_ENCODING_GZIP},
        {"gzip;q=1oops", SETUP_ENCODING_IDENTITY}, {"gzip;q=0.0001", SETUP_ENCODING_IDENTITY},
        {"identity;q=0, *;q=0.1", SETUP_ENCODING_GZIP}, {"*;q=1, gzip;q=0", SETUP_ENCODING_IDENTITY},
        {"gzip;q=0, *;q=1, identity;q=0", SETUP_ENCODING_UNAVAILABLE},
        {"identity;q=0, br", SETUP_ENCODING_UNAVAILABLE}, {"*;q=0", SETUP_ENCODING_UNAVAILABLE},
        {"*;q=0, identity;q=1", SETUP_ENCODING_IDENTITY}, {"", SETUP_ENCODING_IDENTITY},
    };
    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
        char value[64];
        strcpy(value, cases[i].header);
        assert(setup_select_encoding(value, true, true) == cases[i].expected);
    }
    assert(setup_select_encoding(NULL, true, true) == SETUP_ENCODING_IDENTITY);
    assert(setup_select_encoding(NULL, false, true) == SETUP_ENCODING_GZIP);
    char no_identity[] = "gzip,identity;q=0";
    assert(setup_select_encoding(no_identity, true, false) == SETUP_ENCODING_UNAVAILABLE);
    char only_identity[] = "identity";
    assert(setup_select_encoding(only_identity, false, true) == SETUP_ENCODING_UNAVAILABLE);
}

static void portal_dns(void)
{
    static const uint8_t android[] = "\x12\x34\x01\x00\x00\x01\x00\x00\x00\x00\x00\x00"
        "\x11" "ConnectivityCheck" "\x07" "gstatic" "\x03" "com" "\x00\x00\x01\x00\x01";
    static const uint8_t other[] = "\x12\x34\x01\x00\x00\x01\x00\x00\x00\x00\x00\x00"
        "\x07" "outside" "\x07" "invalid" "\x00\x00\x01\x00\x01";
    static const uint8_t answer[] = {0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 0, 0, 4, 192, 168, 4, 1};
    const size_t android_length = sizeof(android) - 1;
    const size_t other_length = sizeof(other) - 1;
    uint8_t packet[512];

    memcpy(packet, android, android_length);
    assert(setup_portal_dns_reply(packet, android_length, sizeof(packet)) == android_length + sizeof(answer));
    assert(packet[0] == 0x12 && packet[1] == 0x34 && packet[2] == 0x81 && packet[3] == 0 && packet[7] == 1);
    assert(!memcmp(packet + android_length, answer, sizeof(answer)));

    memcpy(packet, android, android_length);
    packet[android_length - 3] = 28; // AAAA gets an empty answer.
    assert(setup_portal_dns_reply(packet, android_length, sizeof(packet)) == android_length);
    assert(packet[3] == 0 && packet[7] == 0);
    memcpy(packet, other, other_length);
    assert(setup_portal_dns_reply(packet, other_length, sizeof(packet)) == other_length);
    assert((packet[3] & 15) == 3 && packet[7] == 0);

    memcpy(packet, android, android_length);
    assert(!setup_portal_dns_reply(packet, android_length, android_length));
    assert(!setup_portal_dns_reply(packet, android_length - 1, sizeof(packet)));
    assert(!setup_portal_dns_reply(packet, 0, sizeof(packet)));
    packet[12] = 0xc0;
    assert(!setup_portal_dns_reply(packet, android_length, sizeof(packet)));
    assert(setup_portal_probe_host("CoNnEcTiViTyChEcK.AnDrOiD.CoM"));
    assert(!setup_portal_probe_host("connectivitycheck.gstatic.com.invalid"));
    assert(!setup_portal_probe_host("example.com"));
    assert(setup_ap_client_address((const uint8_t[]){192, 168, 4, 2}));
    assert(!setup_ap_client_address((const uint8_t[]){192, 168, 4, 1}));
    assert(!setup_ap_client_address((const uint8_t[]){192, 168, 4, 255}));
    assert(!setup_ap_client_address((const uint8_t[]){192, 168, 8, 2}));
    puts("Android setup portal: scoped DNS replies, empty AAAA, unknown hosts, truncated input and AP bounds verified.");
}

int main(void)
{
    parse();
    lifecycle();
    persistence();
    direct_persistence();
    content_encoding();
    portal_dns();
}
