#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include "jsapi.h"
#include "js/CallArgs.h"
#include "js/CallAndConstruct.h"
#include "js/CharacterEncoding.h"
#include "js/CompilationAndEvaluation.h"
#include "js/CompileOptions.h"
#include "js/Context.h"
#include "js/ErrorReport.h"
#include "js/Exception.h"
#include "js/GCAPI.h"
#include "js/GlobalObject.h"
#include "js/Initialization.h"
#include "js/Interrupt.h"
#include "js/Object.h"
#include "js/PropertyAndElement.h"
#include "js/Realm.h"
#include "js/RootingAPI.h"
#include "js/SourceText.h"
#include "js/String.h"
#include "js/Value.h"
#include "js/ValueArray.h"

namespace {

const JSClass global_class = {
    "FreeJProbeGlobal", JSCLASS_GLOBAL_FLAGS, &JS::DefaultGlobalClassOps,
    nullptr, nullptr, nullptr,
};
const JSClass binding_class = {
    "FreeJProbeBinding", JSCLASS_HAS_RESERVED_SLOTS(1), nullptr,
    nullptr, nullptr, nullptr,
};

struct EngineShutdown {
    ~EngineShutdown() { JS_ShutDown(); }
};

int failure(const char* message) {
    std::fprintf(stderr, "%s\n", message);
    return 1;
}

bool report_exception(JSContext* cx, const char* expected_file = nullptr) {
    if (!JS_IsExceptionPending(cx))
        return false;

    JS::ExceptionStack exception(cx);
    JS::ErrorReportBuilder report(cx);
    if (JS::StealPendingExceptionStack(cx, &exception) &&
        report.init(cx, exception, JS::ErrorReportBuilder::NoSideEffects)) {
        JS::PrintError(stderr, report, false);
        const auto* error = report.report();
        return !expected_file ||
               (error->filename && std::strcmp(error->filename.c_str(), expected_file) == 0 &&
                error->lineno == 1);
    }
    return false;
}

JSObject* new_global(JSContext* cx) {
    JS::RealmOptions options;
    return JS_NewGlobalObject(cx, &global_class, nullptr, JS::FireOnNewGlobalHook, options);
}

int run_file(JSContext* cx, const char* filename, bool compile_only) {
    JS::RootedObject global(cx, new_global(cx));
    if (!global)
        return failure("Creating the probe global failed");

    JSAutoRealm realm(cx, global);
    if (!JS::InitRealmStandardClasses(cx))
        return failure("Initializing standard classes failed");

    JS::CompileOptions script_options(cx);
    script_options.setFileAndLine(filename, 1);
    if (compile_only) {
        JS::RootedScript script(cx, JS::CompileUtf8Path(cx, script_options, filename));
        if (!script) {
            report_exception(cx);
            return failure("Compiling the probe script failed");
        }
        std::puts("PASS compile-only");
        return 0;
    }

    JS::RootedValue result(cx);
    if (!JS::EvaluateUtf8Path(cx, script_options, filename, &result)) {
        report_exception(cx);
        return failure("Evaluating the probe script failed");
    }
    if (!result.isInt32() || result.toInt32() != 42)
        return failure("Probe script did not return 42");

    std::puts("PASS script returned 42");
    return 0;
}

using Context = std::unique_ptr<JSContext, decltype(&JS_DestroyContext)>;

Context new_context() {
    Context cx(JS_NewContext(32 * 1024 * 1024), JS_DestroyContext);
    if (cx && !JS::InitSelfHostedCode(cx.get()))
        cx.reset();
    return cx;
}

bool evaluate(JSContext* cx, const char* filename, const char* source,
              JS::MutableHandleValue result) {
    JS::CompileOptions options(cx);
    options.setFileAndLine(filename, 1);
    JS::SourceText<mozilla::Utf8Unit> text;
    return text.init(cx, source, std::strlen(source), JS::SourceOwnership::Borrowed) &&
           JS::Evaluate(cx, options, text, result);
}

struct Binding {
    JS::PersistentRootedObject global;
    JS::PersistentRootedObject wrapper;
    const std::string name;
    unsigned calls = 0;

    Binding(JSContext* cx, const char* owner, const char* kind)
        : global(cx), wrapper(cx), name(std::string(owner) + "/" + kind) {}

    ~Binding() {
        if (wrapper)
            JS::SetReservedSlot(wrapper, 0, JS::UndefinedValue());
        if (global)
            JS::SetRealmPrivate(JS::GetObjectRealmOrNull(global), nullptr);
    }

    Binding(const Binding&) = delete;
    Binding& operator=(const Binding&) = delete;
};

bool native_echo(JSContext* cx, unsigned argc, JS::Value* vp) {
    auto args = JS::CallArgsFromVp(argc, vp);
    auto* binding = static_cast<Binding*>(JS::GetRealmPrivate(JS::GetCurrentRealmOrNull(cx)));
    if (!binding || !args.thisv().isObject() ||
        JS::GetClass(&args.thisv().toObject()) != &binding_class ||
        !args.get(0).isString()) {
        JS_ReportErrorASCII(cx, "nativeEcho needs a live binding and a string");
        return false;
    }
    const auto& slot = JS::GetReservedSlot(&args.thisv().toObject(), 0);
    if (slot.isUndefined() || slot.toPrivate() != binding) {
        JS_ReportErrorASCII(cx, "nativeEcho binding does not belong to the active realm");
        return false;
    }

    JS::RootedString input(cx, args[0].toString());
    JS_GC(cx);
    auto utf8 = JS_EncodeStringToUTF8(cx, input);
    if (!utf8)
        return false;
    auto reply = binding->name + ":" + utf8.get();
    JS::RootedString output(cx, JS_NewStringCopyUTF8N(cx, JS::UTF8Chars(reply.data(), reply.size())));
    if (!output)
        return false;
    ++binding->calls;
    args.rval().setString(output);
    return true;
}

bool bind(JSContext* cx, Binding& binding) {
    binding.global = new_global(cx);
    if (!binding.global)
        return false;
    JSAutoRealm realm(cx, binding.global);
    JS::SetRealmPrivate(JS::GetCurrentRealmOrNull(cx), &binding);
    if (!JS::InitRealmStandardClasses(cx))
        return false;
    binding.wrapper = JS_NewObject(cx, &binding_class);
    if (!binding.wrapper)
        return false;
    JS::SetReservedSlot(binding.wrapper, 0, JS::PrivateValue(&binding));
    return JS_DefineProperty(cx, binding.global, "nativeBinding", binding.wrapper, JSPROP_READONLY) &&
           JS_DefineFunction(cx, binding.wrapper, "echo", native_echo, 1, 0);
}

bool expect_echo(JSContext* cx, Binding& binding, const char* initialize,
                 const char* expected, unsigned calls) {
    JSAutoRealm realm(cx, binding.global);
    JS::RootedValue result(cx);
    if (initialize) {
        const auto code = std::string(initialize) +
            "; globalThis.dispatch = () => nativeBinding.echo(globalThis.local)";
        if (!evaluate(cx, binding.name.c_str(), code.c_str(), &result)) {
            report_exception(cx);
            return false;
        }
    }
    if (!JS::Call(cx, binding.global, "dispatch", JS::HandleValueArray::empty(), &result)) {
        report_exception(cx);
        return false;
    }
    if (!result.isString())
        return false;
    JS::RootedString string(cx, result.toString());
    auto actual = JS_EncodeStringToUTF8(cx, string);
    return actual && binding.name + ":" + expected == actual.get() && binding.calls == calls;
}

struct Owner {
    Binding console;
    Binding show;

    Owner(JSContext* cx, const char* name)
        : console(cx, name, "console"), show(cx, name, "show") {}
};

bool check_owner_order(JSContext* cx, bool retire_a) {
    auto a = std::make_unique<Owner>(cx, "A");
    auto b = std::make_unique<Owner>(cx, "B");

    if (!bind(cx, a->console) || !bind(cx, b->console) ||
        !bind(cx, a->show) || !bind(cx, b->show) ||
        !expect_echo(cx, a->console, "globalThis.local = 'caffè ☕ A'",
                     "caffè ☕ A", 1) ||
        !expect_echo(cx, b->console, "globalThis.local = 'caffè ☕ B'",
                     "caffè ☕ B", 1) ||
        !expect_echo(cx, a->show, "globalThis.local = 'répétition 🎭 A'",
                     "répétition 🎭 A", 1) ||
        !expect_echo(cx, b->show, "globalThis.local = 'répétition 🎭 B'",
                     "répétition 🎭 B", 1))
        return false;

    auto& retired = retire_a ? a : b;
    auto& survivor = retire_a ? b : a;
    retired.reset();
    JS_GC(cx);
    if (!expect_echo(cx, survivor->console, nullptr, retire_a ? "caffè ☕ B" : "caffè ☕ A", 2) ||
        !expect_echo(cx, survivor->show, nullptr, retire_a ? "répétition 🎭 B" : "répétition 🎭 A", 2))
        return false;
    survivor.reset();
    JS_GC(cx);
    return true;
}

struct InterruptState {
    bool requested = false;
    bool delivered = false;
};

bool on_interrupt(JSContext* cx) {
    auto* state = static_cast<InterruptState*>(JS_GetContextPrivate(cx));
    if (!state || !state->requested)
        return true;
    state->requested = false;
    state->delivered = true;
    return false;
}

bool request_interrupt(JSContext* cx, unsigned argc, JS::Value* vp) {
    auto* state = static_cast<InterruptState*>(JS_GetContextPrivate(cx));
    state->requested = true;
    JS_RequestInterruptCallback(cx);
    JS::CallArgsFromVp(argc, vp).rval().setUndefined();
    return true;
}

bool check_exception_and_interrupt(JSContext* cx) {
    JS::RootedObject global(cx, new_global(cx));
    if (!global)
        return false;
    JSAutoRealm realm(cx, global);
    if (!JS::InitRealmStandardClasses(cx))
        return false;

    JS::RootedValue result(cx);
    const char* filename = "named-probe-exception.js";
    if (evaluate(cx, filename, "throw new Error('expected exception')", &result) ||
        !report_exception(cx, filename))
        return false;
    std::puts("PASS named exception");

    if (!JS_DefineFunction(cx, global, "requestInterrupt", request_interrupt, 0, 0) ||
        !JS_AddInterruptCallback(cx, on_interrupt))
        return false;
    InterruptState state;
    JS_SetContextPrivate(cx, &state);
    const char* workload = "requestInterrupt(); let sum = 0; "
                           "for (let i = 0; i < 1000000; ++i) sum += i; sum";
    const bool finished = evaluate(cx, "interrupt-probe.js", workload, &result);
    JS_SetContextPrivate(cx, nullptr);
    if (finished || !state.delivered ||
        !evaluate(cx, "after-interrupt.js", "6 * 7", &result) ||
        !result.isInt32() || result.toInt32() != 42)
        return false;
    std::puts("PASS interrupt and recovery");
    return true;
}

int run_ownership(JSContext* cx) {
    if (!check_owner_order(cx, true))
        return failure("Owner A retirement check failed");
    std::puts("PASS owner A retires first, realms and UTF-8 callbacks survive");
    if (!check_owner_order(cx, false))
        return failure("Owner B retirement check failed");
    std::puts("PASS recreated owners, owner B retires first");
    if (!check_exception_and_interrupt(cx))
        return failure("Exception or interruption check failed");

    bool worker_ok = false;
    std::thread worker([&worker_ok] {
        auto worker_cx = new_context();
        if (!worker_cx)
            return;
        Binding binding(worker_cx.get(), "worker", "show");
        worker_ok = bind(worker_cx.get(), binding) &&
                    expect_echo(worker_cx.get(), binding,
                                "globalThis.local = 'worker context'", "worker context", 1);
    });
    worker.join();
    if (!worker_ok)
        return failure("Worker thread context check failed");
    std::puts("PASS independent worker thread context");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    const bool ownership = argc == 2 && std::strcmp(argv[1], "--ownership") == 0;
    const bool compile_only = argc == 3 && std::strcmp(argv[1], "--compile-only") == 0;
    if (argc != 2 && !compile_only) {
        std::fprintf(stderr, "Usage: %s SCRIPT | --ownership | --compile-only SCRIPT\n", argv[0]);
        return 2;
    }

    if (!JS_Init())
        return failure("JS_Init failed");
    const EngineShutdown engine;

    const char* version = JS_GetImplementationVersion();
    std::printf("SpiderMonkey %s\n", version);
    if (std::strcmp(version, "JavaScript-C161.0.1") != 0)
        return failure("Unexpected SpiderMonkey version");

    auto context = new_context();
    if (!context)
        return failure("Initializing the SpiderMonkey context failed");

    return ownership ? run_ownership(context.get())
                     : run_file(context.get(), argv[argc - 1], compile_only);
}
