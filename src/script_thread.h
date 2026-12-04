#pragma once

#include <functional>
#include <optional>
#include <type_traits>

// Internal bridge between the JS owner and the host servicing a synchronous call.
namespace script_thread {
bool is_owner();
bool servicing_host();
void on_owner(const std::function<void()> &work);
void on_host(const std::function<void()> &work);

template<class F> auto from_owner(F work) {
    std::optional<std::invoke_result_t<F>> result;
    on_owner([&] { result.emplace(work()); });
    return std::move(*result);
}
}
