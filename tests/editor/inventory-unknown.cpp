#include "editor/render.h"
#include <frei0r/bundle.h>
#include <cstdlib>
#include <cstring>
#include <iostream>

// --wrap affects the static executable link. Shared libfreej calls instead
// need the exported executable definitions to preempt the registry symbols.
#ifdef FREEJ_TEST_SHARED_BUNDLE
#define __wrap_f0r_bundle_plugin_count f0r_bundle_plugin_count
#define __wrap_f0r_bundle_plugin_by_index f0r_bundle_plugin_by_index
#define __wrap_f0r_bundle_plugin_by_id f0r_bundle_plugin_by_id
#endif

namespace {
int reject_init() { return 0; }
void no_deinit() {}
// Metadata callbacks must never run after initialization has failed.
void unsafe_info(f0r_plugin_info_t *) { std::abort(); }
void unsafe_parameter(f0r_param_info_t *, int) { std::abort(); }
f0r_instance_t no_construct(unsigned, unsigned) { std::abort(); }
void no_destruct(f0r_instance_t) { std::abort(); }
void no_set(f0r_instance_t, f0r_param_t, int) { std::abort(); }
void no_get(f0r_instance_t, f0r_param_t, int) { std::abort(); }
void no_update(f0r_instance_t, double, const uint32_t *, uint32_t *) { std::abort(); }
const f0r_plugin_descriptor_t descriptor{F0R_PLUGIN_DESCRIPTOR_SIZE, F0R_PLUGIN_DESCRIPTOR_VERSION,
    "xfade0r", reject_init, no_deinit, unsafe_info, unsafe_parameter,
    no_construct, no_destruct, no_set, no_get, no_update, nullptr};
}
extern "C" size_t __wrap_f0r_bundle_plugin_count() { return 1; }
extern "C" const f0r_plugin_descriptor_t *__wrap_f0r_bundle_plugin_by_index(size_t index) {
    return index == 0 ? &descriptor : nullptr;
}
extern "C" const f0r_plugin_descriptor_t *__wrap_f0r_bundle_plugin_by_id(const char *id) {
    return id && std::strcmp(id, descriptor.id) == 0 ? &descriptor : nullptr;
}
int main() {
    std::cout << freej_edit::edit_capabilities().dump() << '\n';
}
