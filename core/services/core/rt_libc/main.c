#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <libc_check.h>

int main(void) {
    const bharat_bootstrap_info_t *boot = &bharat_runtime_get_startup()->bootstrap;
    const bh_share_child_t self = {.process_cap = (uint32_t)boot->self_process_cap,
        .receive_cap = (uint32_t)boot->service_receive_endpoint,
        .event_cap = (uint32_t)boot->system_control_endpoint};
    const int32_t step = bh_libc_run_child(&self, boot->online_core_mask, boot->home_core_id);
    (void)bh_share_report(&self, BH_BOOTSTRAP_EVENT_FAILED, step);
    return step;
}
