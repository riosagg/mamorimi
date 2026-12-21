/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "device_identity.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "esp_mac.h"

static char id[DEVICE_ID_LENGTH+1], hostname[DEVICE_HOST_LENGTH], url[DEVICE_URL_LENGTH], ap_name[DEVICE_AP_LENGTH];

void device_identity_format(const uint8_t sta[6], const uint8_t ap[6])
{
    snprintf(id,sizeof(id),"%02x%02x%02x%02x%02x%02x",sta[0],sta[1],sta[2],sta[3],sta[4],sta[5]);
    snprintf(hostname,sizeof(hostname),"mamorimi-%s",id);
    snprintf(url,sizeof(url),"https://%s.local/",hostname);
    snprintf(ap_name,sizeof(ap_name),"mamorimi-%02X%02X%02X",ap[3],ap[4],ap[5]);
}

esp_err_t device_identity_init(void)
{
    uint8_t sta[6],ap[6];
    esp_err_t e=esp_read_mac(sta,ESP_MAC_WIFI_STA);
    if(e==ESP_OK)e=esp_read_mac(ap,ESP_MAC_WIFI_SOFTAP);
    if(e==ESP_OK)device_identity_format(sta,ap);
    return e;
}
const char *device_id(void){return id;}
const char *device_hostname(void){return hostname;}
const char *device_url(void){return url;}
const char *device_ap_name(void){return ap_name;}

static bool allowed_authority(const char *authority,const char *ip,bool setup)
{
    if(!authority || strlen(authority)>80)return false;
    char dns[DEVICE_HOST_LENGTH+7],with_port[88];
    snprintf(dns,sizeof(dns),"%s.local",hostname);
    const char *names[]={setup?"192.168.4.1":ip,setup?"192.168.4.1":dns};
    for(unsigned i=0;i<2;++i){
        if(!names[i] || !names[i][0])continue;
        if(!strcasecmp(authority,names[i]))return true;
        snprintf(with_port,sizeof(with_port),"%s:%u",names[i],setup?80:443);
        if(!strcasecmp(authority,with_port))return true;
    }
    return false;
}

bool device_request_origin(const char *host,const char *origin,const char *ip,bool setup)
{
    if(!allowed_authority(host,ip,setup))return false;
    if(!origin || !origin[0])return true; // Non-browser USB/CLI clients still need the action header and cookie.
    const char *prefix=setup?"http://":"https://";
    size_t length=strlen(prefix);
    return !strncasecmp(origin,prefix,length) && allowed_authority(origin+length,ip,setup);
}
