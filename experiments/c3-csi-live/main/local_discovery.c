/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "local_discovery.h"
#include <string.h>
#include <stdatomic.h>
#include "device_identity.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "mdns.h"
#include "sdkconfig.h"

static bool started;
static int64_t next_attempt;
static atomic_int state;
const char *local_discovery_state(void){static const char *const names[]={"waiting","published","unavailable","name_changed"};return names[atomic_load(&state)];}
static void name_changed(const char *name,void *arg){(void)arg;atomic_store(&state,name && !strcmp(name,device_hostname())?1:3);}

void local_discovery_tick(void)
{
    if(started)return;
    int64_t now=esp_timer_get_time();
    if(now<next_attempt)return;
    next_attempt=now+60000000;
    unsigned before=esp_get_free_heap_size();
    esp_err_t error=mdns_init();
    bool initialized=error==ESP_OK;
    if(!error)error=mdns_register_hostname_changed_callback(name_changed,NULL);
    if(!error)error=mdns_hostname_set(device_hostname());
    mdns_txt_item_t txt[]={{"path","/"},{"target",CONFIG_IDF_TARGET}};
    if(!error)error=mdns_service_add(NULL,"_https","_tcp",443,txt,2);
    if(error){if(initialized)mdns_free();atomic_store(&state,2);ESP_LOGW("local_discovery","mDNS unavailable: %s",esp_err_to_name(error));return;}
    started=true;atomic_store(&state,1);
    unsigned after=esp_get_free_heap_size();
    ESP_LOGI("local_discovery","Dashboard hostname published: %s.local; heap cost %u bytes; minimum heap %u bytes",device_hostname(),before>after?before-after:0,(unsigned)esp_get_minimum_free_heap_size());
}
