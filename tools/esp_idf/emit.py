"""Static IDF provider receipts and reversible hosted lifecycle."""

from tools.configure.generation.calls import Address, DirectCall


def faces(ir):
    for item in ir.bindings:
        name = item.kind
        if name == "timer":
            yield "nx_esp_timer_t", name, name
        else:
            yield f"nx_{name}_port_t", name, name + ".port"
        if name in ("spi", "i2c"):
            yield f"nx_{name}_endpoint_t", name + "_endpoint", name + ".endpoint"


def header(ir):
    declarations = "\n".join(
        f"const {ctype}* nx_idf_{name}(void);" for ctype, name, _ in faces(ir))
    return f"""\
#ifndef NX_IDF_BINDINGS_H
#define NX_IDF_BINDINGS_H
#include "nexus/core/lifecycle.h"
#include "nexus/espressif/io.h"
#include "nexus/espressif/peripherals.h"
#ifdef __cplusplus
extern "C" {{
#endif

/* Use one pinned owner task. Quiesce consumers before detach. After a
 * failed cleanup retry detach until IDLE before releasing any resource. */
nx_result_t nx_idf_attach(void);
nx_result_t nx_idf_detach(void);
nx_result_t nx_idf_snapshot(nx_lifecycle_state_t* out);

/* Stable faces, usable only while ACTIVE. GPIO mask is 1. */
{declarations}

#ifdef __cplusplus
}}
#endif
#endif
"""


def provider(item):
    name = item.kind
    ref = Address(name)
    acquire = DirectCall(f"nx_esp_{name}_init", (ref, *item.arguments))
    if name == "uart":
        release = "uart.owned ? nx_uart_port_stop(&uart.port) : NX_SUCCESS"
    else:
        release = DirectCall(f"nx_esp_{name}_stop", (ref,)).render()
    return f"""\
static nx_esp_{name}_t {name};

static nx_result_t admit_{name}(void* state, const void* config) {{
    (void)state;
    (void)config;
    return {name}.owned ? NX_ERROR_BUSY : NX_SUCCESS;
}}

static nx_lifecycle_acquisition_t acquire_{name}(void* state, const void* config) {{
    (void)state;
    (void)config;
    nx_result_t result = {acquire.render()};
    return (nx_lifecycle_acquisition_t){{result, {name}.owned}};
}}

static nx_result_t release_{name}(void* state, const void* config) {{
    (void)state;
    (void)config;
    return {release};
}}

static const nx_lifecycle_ops_t ops_{name} = {{
    admit_{name}, acquire_{name}, release_{name}
}};
"""


def source(ir):
    providers = "\n".join(map(provider, ir.bindings))
    entries = "\n".join(f"    {{&ops_{item.kind}, NULL, NULL}}," for item in ir.bindings)
    accessors = "\n".join(
        f"const {ctype}* nx_idf_{name}(void) {{ return &{member}; }}"
        for ctype, name, member in faces(ir))
    return f"""\
#include "sdkconfig.h"
#include "nx_idf_bindings.h"
#include "nexus/os/esp_idf.h"
#include "nexus/platform/hosted.h"

#ifndef CONFIG_IDF_TARGET_{ir.target.upper()}
#error "Assembly and IDF target differ"
#endif
#if CONFIG_FREERTOS_NUMBER_OF_CORES != {ir.runtime.cores} || CONFIG_FREERTOS_HZ != {ir.runtime.tick_hz}
#error "Stale scheduler configuration"
#endif
#if defined(CONFIG_SPIRAM) != {int(ir.runtime.psram)}
#error "Stale PSRAM configuration"
#endif

{providers}
static nx_hosted_t host;
static const nx_lifecycle_entry_t entries[] = {{
{entries}
}};
static const nx_lifecycle_plan_t plan = {{
    entries, sizeof(entries) / sizeof(entries[0]), nx_idf_hosted_check, NULL
}};

nx_result_t nx_idf_attach(void) {{
    return nx_hosted_attach(&host, &plan);
}}

nx_result_t nx_idf_detach(void) {{
    return nx_hosted_detach(&host, &plan);
}}

nx_result_t nx_idf_snapshot(nx_lifecycle_state_t* out) {{
    return nx_hosted_snapshot(&host, out);
}}

{accessors}
"""
