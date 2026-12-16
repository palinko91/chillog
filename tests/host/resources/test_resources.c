#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Include the production TU so reset tests can reset BSS while retaining
 * the RTC record, without adding a test-only firmware entry point. */
#include "../../../main/app_resources.c"

static _Thread_local bool inside_hook;
static atomic_llong clock_us;
static atomic_uint queries;
static esp_alloc_failed_hook_t installed_hook;
static unsigned registrations, infos, warnings, errors, retained_reports;
static char last_error[512];
static atomic_uint producers_done;

void *__real_malloc(size_t);
void *__real_calloc(size_t,size_t);
void *__real_realloc(void *,size_t);
void __real_free(void *);
void *__wrap_malloc(size_t n) { assert(!inside_hook); return __real_malloc(n); }
void *__wrap_calloc(size_t n,size_t z) { assert(!inside_hook); return __real_calloc(n,z); }
void *__wrap_realloc(void *p,size_t n) { assert(!inside_hook); return __real_realloc(p,n); }
void __wrap_free(void *p) { assert(!inside_hook); __real_free(p); }

const char *esp_err_to_name(esp_err_t e) { return e ? "TEST_ERROR" : "ESP_OK"; }
int64_t esp_timer_get_time(void) { return atomic_load(&clock_us); }
esp_err_t heap_caps_register_failed_alloc_callback(esp_alloc_failed_hook_t cb) {
    assert(!inside_hook); installed_hook=cb; registrations++; return ESP_OK;
}
size_t heap_caps_get_free_size(uint32_t caps) {
    assert(!inside_hook); atomic_fetch_add(&queries,1);
    if (caps==(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)) return 50000;
    if (caps==(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA)) return 42000;
    assert(caps==(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)); return 7800000;
}
size_t heap_caps_get_minimum_free_size(uint32_t caps) {
    assert(!inside_hook); atomic_fetch_add(&queries,1);
    assert(caps==(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)); return 36000;
}
size_t heap_caps_get_largest_free_block(uint32_t caps) {
    assert(!inside_hook); atomic_fetch_add(&queries,1);
    if (caps==(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)) return 22000;
    if (caps==(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA)) return 20000;
    assert(caps==(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)); return 7600000;
}
void resource_test_log(char level,const char *tag,const char *fmt,...) {
    assert(!inside_hook); assert(!strcmp(tag,"RESOURCE"));
    if (level=='I') infos++;
    if (level=='W') warnings++;
    if (level=='E') {
        errors++;
        va_list ap; va_start(ap,fmt); vsnprintf(last_error,sizeof(last_error),fmt,ap); va_end(ap);
        if (strstr(last_error,"previous_boot_alloc_fail")) retained_reports++;
    }
}
static void trigger(size_t n,uint32_t caps) {
    inside_hook=true;
    installed_hook(n,caps,(const char *)1); /* caller must not be dereferenced */
    inside_hook=false;
}
static void reset_bss_only(void) {
    atomic_store(&s_failures,0); atomic_store(&s_pending,0);
    s_initialized=false; s_radio_seen=false; s_last_radio=false; s_next_log_us=0;
    installed_hook=NULL;
}
static void *producer(void *unused) {
    (void)unused;
    for (unsigned i=0;i<3000;i++) trigger(128+i,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
    atomic_fetch_add(&producers_done,1);
    return NULL;
}
/* WF27 T1: task/integrity doubles for the current diagnostic paths
 * (lean per-stage accumulation + guarded transition report). */
static bool integrity_ok = true;
UBaseType_t uxTaskGetStackHighWaterMark(void *task) {
    (void)task; assert(!inside_hook); return 1104;
}
const char *pcTaskGetName(void *task) {
    (void)task; assert(!inside_hook); return "resource-test";
}
bool heap_caps_check_integrity_all(bool print_errors) {
    (void)print_errors; assert(!inside_hook); return integrity_ok;
}
int main(void) {
    /* Simulated cold boot with a torn/uninitialized RTC record. */
    s_retained.magic=FAILURE_MAGIC; s_retained.check=0;
    atomic_store(&clock_us,1000);
    app_resources_init(); app_resources_init();
    assert(registrations==1 && retained_reports==0 && installed_hook);
    app_resource_snapshot_t s; app_resources_read(&s); app_resources_read(NULL);
    assert(s.internal_free==50000 && s.internal_min==36000 && s.internal_largest==22000);
    assert(s.dma_free==42000 && s.dma_largest==20000 && s.psram_free==7800000);
    assert(s.allocation_failures==0);

    unsigned n=infos;
    app_resources_poll(false); assert(infos==n+1); n=infos;
    atomic_store(&clock_us,5000000); app_resources_poll(false); assert(infos==n);
    app_resources_poll(true); assert(infos==n+1); n=infos;
    atomic_store(&clock_us,36000000); app_resources_poll(true); assert(infos==n+1);

    unsigned q=atomic_load(&queries), e=errors;
    trigger(123,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
    trigger(456,MALLOC_CAP_DMA); trigger(789,MALLOC_CAP_SPIRAM);
    assert(errors==e && atomic_load(&queries)==q); /* hook does no I/O or heap query */
    assert(s_retained.magic==FAILURE_MAGIC && s_retained.bytes==123);
    app_resources_read(&s); assert(s.allocation_failures==3);
    app_resources_poll(true);
    assert(errors==e+1 && strstr(last_error,"bytes=123") && strstr(last_error,"total=3"));
    assert(s_retained.magic==0 && atomic_load(&s_pending)==0);

    /* An abort before polling must retain the failure across simulated reset. */
    atomic_store(&clock_us,INT64_C(0x123456789));
    trigger(2048,MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL);
    reset_bss_only(); app_resources_init();
    assert(retained_reports==1 && strstr(last_error,"bytes=2048"));
    assert(strstr(last_error,"uptime_us=4886718345"));
    assert(s_retained.magic==0);
    reset_bss_only(); app_resources_init(); assert(retained_reports==1);

    /* A torn commit must never be reported as genuine evidence. */
    s_retained.magic=FAILURE_MAGIC; s_retained.bytes=13; s_retained.check=17;
    reset_bss_only(); app_resources_init(); assert(retained_reports==1);

    /* Concurrent producer callbacks with a polling consumer. */
    pthread_t threads[4];
    for (unsigned i=0;i<4;i++) assert(!pthread_create(&threads[i],NULL,producer,NULL));
    while (atomic_load(&producers_done)!=4) app_resources_poll(true);
    for (unsigned i=0;i<4;i++) assert(!pthread_join(threads[i],NULL));
    app_resources_poll(true); app_resources_read(&s);
    assert(s.allocation_failures==12000 && atomic_load(&s_pending)==0);
    assert(warnings==0); /* fixture has adequate internal headroom */

    /* WF27 T1: lean diagnostic accumulation + guarded transition report.
     * Host builds run the lean path (no CONFIG_CHILLOG_DIAG_FULL_HEAP). */
    assert(app_resources_diag_full()==false);
    app_resources_diag_accum_reset();
    assert(app_resources_diag("test-stage"));
    assert(app_resources_diag("test-stage-2"));
    { uint32_t stages=0, min_hw=0; int64_t total_us=0;
      app_resources_diag_accum_get(&stages,&min_hw,&total_us);
      assert(stages==2 && min_hw==1104 && total_us>=0);
      app_resources_diag_accum_get(NULL,NULL,NULL);
      app_resources_diag_accum_reset();
      app_resources_diag_accum_get(&stages,&min_hw,&total_us);
      assert(stages==0 && min_hw==0 && total_us==0); }
    integrity_ok=true;
    assert(app_resources_diag("test-stage"));
    assert(app_resources_diag_transition_done("test")==true);
    /* A failing integrity check refuses the transition truthfully. */
    integrity_ok=false;
    assert(app_resources_diag_transition_done("test")==false);
    assert(strstr(last_error,"heap CORRUPT"));
    integrity_ok=true;

    puts("resources: snapshots, bounded logs, allocation-free callback, coalescing, reset retention, torn record, lean diag accumulation/transition and concurrent producers PASS");
    return 0;
}
