#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/random.h>
#include "dashboard_access.h"
#include "device_identity.h"
#include "wifi_settings.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/x509_crt.h"

typedef struct {int handle;char key[24];unsigned char data[1024],pending[1024];size_t size,pending_size;bool used,dirty;} entry_t;
static entry_t entries[16];static const char *fail_key;
static entry_t *entry(int h,const char *key){for(unsigned i=0;i<16;++i)if(entries[i].used&&entries[i].handle==h&&!strcmp(entries[i].key,key))return &entries[i];for(unsigned i=0;i<16;++i)if(!entries[i].used){entries[i].used=true;entries[i].handle=h;snprintf(entries[i].key,24,"%s",key);return &entries[i];}abort();}
int nvs_get_blob(int h,const char *key,void *out,size_t *size){entry_t *e=entry(h,key);if(!e->size)return ESP_ERR_NVS_NOT_FOUND;if(*size<e->size)return ESP_ERR_INVALID_SIZE;memcpy(out,e->data,e->size);*size=e->size;return ESP_OK;}
int nvs_set_blob(int h,const char *key,const void *in,size_t size){entry_t *e=entry(h,key);assert(size<=sizeof(e->pending));memcpy(e->pending,in,size);e->pending_size=size;e->dirty=true;return ESP_OK;}
int nvs_commit(int h){for(unsigned i=0;i<16;++i)if(entries[i].handle==h&&entries[i].dirty&&fail_key&&!strcmp(entries[i].key,fail_key)){for(unsigned j=0;j<16;++j)if(entries[j].handle==h)entries[j].dirty=false;return ESP_FAIL;}for(unsigned i=0;i<16;++i)if(entries[i].handle==h&&entries[i].dirty){memcpy(entries[i].data,entries[i].pending,entries[i].pending_size);entries[i].size=entries[i].pending_size;entries[i].dirty=false;}return ESP_OK;}
int nvs_erase_key(int h,const char *key){entry_t *e=entry(h,key);e->pending_size=0;e->dirty=true;return ESP_OK;}
static void seed(int h,const char *key,const void *p,size_t n){assert(!nvs_set_blob(h,key,p,n));assert(!nvs_commit(h));}
void bootloader_random_enable(void){}
void bootloader_random_disable(void){}
void esp_fill_random(void *out,size_t n){assert(getrandom(out,n,0)==(long)n);}
int64_t esp_timer_get_time(void){return 1000000;}
int esp_read_mac(uint8_t *out,int type){uint8_t mac[]={0x12,0x34,0x56,0xab,0xcd,0xef};if(type==2)mac[5]=0xf0;memcpy(out,mac,6);return ESP_OK;}
static int random_bytes(void *ctx,unsigned char *out,size_t n){(void)ctx;esp_fill_random(out,n);return 0;}
typedef struct {uint16_t cert_length,key_length;unsigned char cert[512],key[180];} old_tls_t;
static old_tls_t legacy;
static void make_legacy(const char *dns){mbedtls_pk_context key;mbedtls_pk_init(&key);assert(!mbedtls_pk_setup(&key,mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)));assert(!mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1,mbedtls_pk_ec(key),random_bytes,NULL));int n=mbedtls_pk_write_key_der(&key,legacy.key,sizeof(legacy.key));assert(n>0);legacy.key_length=n;mbedtls_x509write_cert cert;mbedtls_x509write_crt_init(&cert);mbedtls_x509write_crt_set_version(&cert,2);mbedtls_x509write_crt_set_md_alg(&cert,MBEDTLS_MD_SHA256);assert(!mbedtls_x509write_crt_set_subject_name(&cert,"CN=Mimamori Dashboard"));assert(!mbedtls_x509write_crt_set_issuer_name(&cert,"CN=Mimamori Dashboard"));if(dns){const char *name=dns;mbedtls_x509_san_list san={.node={.type=MBEDTLS_X509_SAN_DNS_NAME,.san={.unstructured_name={.p=(unsigned char*)name,.len=strlen(name)}}}};assert(!mbedtls_x509write_crt_set_subject_alternative_name(&cert,&san));}unsigned char serial=1;assert(!mbedtls_x509write_crt_set_serial_raw(&cert,&serial,1));assert(!mbedtls_x509write_crt_set_validity(&cert,"20240101000000","20491231235959"));mbedtls_x509write_crt_set_subject_key(&cert,&key);mbedtls_x509write_crt_set_issuer_key(&cert,&key);n=mbedtls_x509write_crt_der(&cert,legacy.cert,sizeof(legacy.cert),random_bytes,NULL);assert(n>0);legacy.cert_length=n;mbedtls_x509write_crt_free(&cert);mbedtls_pk_free(&key);seed(1,"dashboard_tls1",&legacy,sizeof(legacy));}
static void test_password_policy(void)
{
    // A previous release could store four Japanese characters (12 bytes).
    const char old[] = "あいうえ";
    struct { unsigned char salt[16], hash[32]; } record = {.salt = {1, 2, 3}};
    assert(!mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const uint8_t *)old,
        strlen(old), record.salt, sizeof(record.salt), 100000, sizeof(record.hash), record.hash));
    seed(1, "viewer_pwd1", &record, sizeof(record));
    assert(dashboard_access_init(1, 2) == ESP_OK);
    assert(dashboard_password_matches(old, strlen(old)));
    assert(dashboard_password_save(old, strlen(old)) == ESP_ERR_INVALID_ARG);
    assert(dashboard_password_matches(old, strlen(old)));

    char ascii[73];
    memset(ascii, 'a', sizeof(ascii));
    assert(!dashboard_new_password_valid(ascii, 11));
    assert(dashboard_new_password_valid(ascii, 12));
    assert(dashboard_new_password_valid(ascii, 72));
    assert(!dashboard_new_password_valid(ascii, 73));
    const char max[] = "あいうえおかきくけこさし" "すせそたちつてとなにぬね";
    assert(strlen(max) == 72 && dashboard_new_password_valid(max, 72));
    const char mixed[] = "123456789éあ😀";
    assert(!dashboard_new_password_valid(mixed, strlen(mixed) - 4));
    assert(!dashboard_new_password_valid(mixed + 1, strlen(mixed) - 1));
    assert(dashboard_password_save(mixed, strlen(mixed)) == ESP_OK);
    assert(dashboard_password_matches(mixed, strlen(mixed)));
    assert(!dashboard_password_matches(old, strlen(old)));

    // Even a valid prefix cannot hide a malformed suffix.
    const char *invalid[] = {"\x80", "\xc0\x80", "\xc2", "\xe0\x80\x80", "\xed\xa0\x80",
                            "\xe3\x81x", "\xf0\x80\x80\x80", "\xf0\x9f\x98", "\xf4\x90\x80\x80", "\xf5\x80\x80\x80"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        size_t n = strlen(invalid[i]);
        memcpy(ascii + 12, invalid[i], n);
        assert(dashboard_password_save(ascii, 12 + n) == ESP_ERR_INVALID_ARG);
    }
    ascii[12] = '\0';
    assert(dashboard_password_save(ascii, 13) == ESP_ERR_INVALID_ARG);
    assert(dashboard_password_matches(mixed, strlen(mixed)));
}

int main(void){
 assert(!device_identity_init());assert(!strcmp(device_id(),"123456abcdef"));assert(!strcmp(device_url(),"https://mamorimi-123456abcdef.local/"));assert(!strcmp(device_ap_name(),"mamorimi-ABCDF0"));
 assert(device_request_origin("mamorimi-123456abcdef.local","https://mamorimi-123456abcdef.local","10.1.2.3",false));
 assert(device_request_origin("10.1.2.3:443",NULL,"10.1.2.3",false));assert(!device_request_origin("10.1.2.3","https://evil.example","10.1.2.3",false));assert(!device_request_origin("mamorimi-123456abcdef.local.attacker",NULL,"10.1.2.3",false));assert(!device_request_origin("mamorimi-123456abcdef.local:80",NULL,"10.1.2.3",false));assert(device_request_origin("192.168.4.1","http://192.168.4.1",NULL,true));assert(!device_request_origin("10.1.2.3",NULL,"10.1.2.3",true));
 unsigned char secret[16]={1,2,3,4,5};seed(1,"browser_key",secret,sizeof(secret));
 struct {unsigned char salt[16],hash[32];} password={.salt={7,8,9}};const char *pass="FixturePassword2026";
 assert(!mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,(const unsigned char*)pass,strlen(pass),password.salt,16,100000,32,password.hash));seed(1,"viewer_pwd1",&password,sizeof(password));make_legacy(NULL);
 fail_key="setup_key1";assert(dashboard_access_init(1, 2)!=ESP_OK);assert(!memcmp(entry(1,"browser_key")->data,secret,sizeof(secret)));fail_key=NULL;assert(!dashboard_access_init(1, 2));assert(dashboard_password_set());assert(dashboard_password_matches(pass,strlen(pass)));assert(!dashboard_password_matches("FixtureWrong2026",16));
 {unsigned elapsed=0;assert(dashboard_password_verify(pass,strlen(pass),&elapsed));assert(!dashboard_password_verify("FixtureWrong2026",16,NULL));assert(dashboard_password_benchmark(&elapsed));
  uint8_t reference[32];assert(!mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,(const uint8_t*)pass,strlen(pass),password.salt,16,100000,32,reference));assert(!memcmp(reference,password.hash,sizeof(reference)));
  test_password_policy();
  const char utf8[]="あいうえおかきくけこさし";assert(dashboard_password_save(utf8,strlen(utf8))==ESP_OK);assert(dashboard_password_verify(utf8,strlen(utf8),NULL));assert(!dashboard_password_verify(pass,strlen(pass),NULL));
  struct {unsigned char salt[16],hash[32];} fixed;size_t fixed_size=sizeof(fixed);assert(!nvs_get_blob(1,"viewer_pwd1",&fixed,&fixed_size));
  assert(!mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,(const uint8_t*)utf8,strlen(utf8),fixed.salt,16,100000,32,reference));assert(!memcmp(reference,fixed.hash,sizeof(reference)));
  assert(dashboard_password_save(pass,strlen(pass))==ESP_OK);}
 unsigned char expected[32];assert(!mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),secret,16,(const unsigned char*)"Mimamori setup WPA",18,expected));char ap[33],expected_ap[33];for(int i=0;i<16;++i)snprintf(expected_ap+2*i,3,"%02x",expected[i]);assert(!dashboard_ap_password(ap));assert(!strcmp(ap,expected_ap));
 dashboard_tls_t tls;fail_key="tls_dns3";assert(dashboard_tls_get(&tls)!=ESP_OK);assert(!memcmp(entry(1,"dashboard_tls1")->data,&legacy,sizeof(legacy)));fail_key=NULL;assert(!dashboard_access_init(1, 2));assert(!dashboard_tls_get(&tls));assert(tls.key_length==legacy.key_length);assert(!memcmp(tls.key,legacy.key+sizeof(legacy.key)-legacy.key_length,tls.key_length));
 mbedtls_x509_crt parsed;mbedtls_x509_crt_init(&parsed);assert(!mbedtls_x509_crt_parse_der(&parsed,tls.cert,tls.cert_length));mbedtls_x509_subject_alternative_name san;assert(!mbedtls_x509_parse_subject_alt_name(&parsed.subject_alt_names.buf,&san));assert(san.type==MBEDTLS_X509_SAN_DNS_NAME);const char *dns="mamorimi-123456abcdef.local";assert(san.san.unstructured_name.len==strlen(dns));assert(!memcmp(san.san.unstructured_name.p,dns,strlen(dns)));mbedtls_x509_crt_free(&parsed);
 char fingerprint[65],again[65];assert(dashboard_fingerprint(fingerprint));assert(!dashboard_access_init(1, 2));assert(!dashboard_tls_get(&tls));assert(dashboard_fingerprint(again)&&!strcmp(fingerprint,again));assert(!strcmp(ap,expected_ap));
 for(unsigned i=0;i<16;++i)if(entries[i].handle==1)entries[i]=(entry_t){0};assert(!dashboard_access_init(1, 2));assert(!dashboard_password_set());assert(!dashboard_ap_password(ap)&&!strcmp(ap,expected_ap));assert(!dashboard_tls_get(&tls));assert(dashboard_fingerprint(again)&&!strcmp(fingerprint,again));
 wifi_config_t wifi;
 wifi_credentials_t candidate={.ssid="FixtureWifi",.password="FixtureNetworkPassword"};
 assert(wifi_settings_load(1,&wifi)==ESP_ERR_NOT_FOUND);
 fail_key="wifi_cfg1";assert(wifi_settings_save(1,&candidate)!=ESP_OK);
 assert(wifi_settings_load(1,&wifi)==ESP_ERR_NOT_FOUND);
 fail_key=NULL;assert(!wifi_settings_save(1,&candidate));
 assert(!wifi_settings_load(1,&wifi) && !strcmp((char*)wifi.sta.ssid,"FixtureWifi"));
 // Upgrade an already deployed tls_dns1 identity, keep its key and the old
 // record for rollback, and keep the new certificate stable on later boots.
 make_legacy("mimamori-123456abcdef.local");seed(2,"tls_dns1",&legacy,sizeof(legacy));
 assert(!nvs_erase_key(2,"tls_dns3")&&!nvs_commit(2));
 fail_key="tls_dns3";assert(dashboard_tls_get(&tls)!=ESP_OK);
 assert(!memcmp(entry(2,"tls_dns1")->data,&legacy,sizeof(legacy)));
 fail_key=NULL;assert(!dashboard_tls_get(&tls));
 assert(tls.key_length==legacy.key_length&&!memcmp(tls.key,legacy.key+sizeof(legacy.key)-legacy.key_length,tls.key_length));
 mbedtls_x509_crt_init(&parsed);assert(!mbedtls_x509_crt_parse_der(&parsed,tls.cert,tls.cert_length));
 assert(!mbedtls_x509_parse_subject_alt_name(&parsed.subject_alt_names.buf,&san));
 assert(san.san.unstructured_name.len==strlen(dns)&&!memcmp(san.san.unstructured_name.p,dns,strlen(dns)));mbedtls_x509_crt_free(&parsed);
 assert(tls.cert_length!=legacy.cert_length||memcmp(tls.cert,legacy.cert+sizeof(legacy.cert)-legacy.cert_length,tls.cert_length));
 assert(dashboard_fingerprint(fingerprint));assert(!dashboard_access_init(1, 2)&&!dashboard_tls_get(&tls));assert(dashboard_fingerprint(again)&&!strcmp(fingerprint,again));
 assert(!dashboard_ap_password(ap)&&!strcmp(ap,expected_ap));assert(!memcmp(entry(2,"tls_dns1")->data,&legacy,sizeof(legacy)));
 assert(!device_request_origin("mimamori-123456abcdef.local","https://mimamori-123456abcdef.local","10.1.2.3",false));
 // Also accept the interim DNS record without replacing the older record.
 old_tls_t first_dns=legacy;make_legacy("momorimi-123456abcdef.local");seed(2,"tls_dns2",&legacy,sizeof(legacy));
 assert(!nvs_erase_key(2,"tls_dns3")&&!nvs_commit(2));fail_key="tls_dns3";
 assert(dashboard_tls_get(&tls)!=ESP_OK);assert(!memcmp(entry(2,"tls_dns1")->data,&first_dns,sizeof(first_dns)));
 fail_key=NULL;assert(!dashboard_tls_get(&tls));assert(tls.key_length==legacy.key_length&&!memcmp(tls.key,legacy.key+sizeof(legacy.key)-legacy.key_length,tls.key_length));
 assert(!memcmp(entry(2,"tls_dns2")->data,&legacy,sizeof(legacy)));assert(dashboard_fingerprint(fingerprint));
 assert(!dashboard_access_init(1, 2)&&!dashboard_tls_get(&tls));assert(dashboard_fingerprint(again)&&!strcmp(fingerprint,again));
 puts("Identity verified with real mbedTLS: password/AP compatibility, PBKDF2 reference derivation (ASCII and UTF-8), wrong password, dummy benchmark, failed-save rollback, same TLS key, mamorimi DNS migration/rollback record, stable post-migration fingerprint, separate reset domains, saved Wi-Fi and Host/Origin rejection.");
}
