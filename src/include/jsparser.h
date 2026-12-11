/*  FreeJ
 *
 *  Copyright (C) 2004
 *  Silvano Galliani aka kysucix <kysucix@dyne.org>
 *  Denis Rojo aka jaromil <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 2 of the License,
 * or (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * Please refer to the GNU Public License for more details.
 *
 * You should have received a copy of the GNU Public License along with
 * this source code; if not, write to:
 * Free Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 * "$Id$"
 *
 */

#ifndef __JSPARSER_H__
#define __JSPARSER_H__

#include <context.h>
#include <config.h>
#ifdef WITH_JAVASCRIPT

/*
 * Tune this to avoid wasting space for shallow stacks, while saving on
 * malloc overhead/fragmentation for deep or highly-variable stacks. */
#define STACK_CHUNK_SIZE    8192

#include <linklist.h>
#include <js/Realm.h>
#include <jsapi.h> // spidermonkey header
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

class JsRealmScope;
class OscController;
class ControllerListener;
class JsBeatSource;

using ShowId = std::uint64_t;

// Legacy single-engine observation hook (including the native replay observer).
// Borrowed pointer to the last initialized engine, cleared when that engine retires.
// Script bindings resolve their owner through the active JSContext.
extern Context *global_environment;

void js_debug_property(JSContext *cx, JS::Value val);
void js_debug_argument(JSContext *cx, JS::Value val);

// Each script execution owns a rooted global in its thread's shared context.
class JsExecutionContext : public Entry {
    friend class JsParser;
    friend class JsRealmScope;
    friend class OscController;
    friend class Controller;
    friend class ControllerListener;
    friend class VideoEncoder;
public:
    JsExecutionContext(JsParser *jsParser);
    ~JsExecutionContext();
    JsParser *owner_parser() const { return parser; }
    JSObject *global() const { return obj; }
#ifdef WITH_AUDIO
    void own_beat_source(std::shared_ptr<JsBeatSource> source);
    bool accepts_beat_callbacks() const;
    std::uint64_t next_beat_binding() { return ++binding_generation_; }
#endif
    std::weak_ptr<void> picture_lifetime() const { return picture_lifetime_; }
#ifdef WITH_LUNASVG
    JSObject *svg_node_prototype(bool text) const {
        return text ? svg_text_prototype_ : svg_node_prototype_;
    }
#endif
private:
    template <class T>
    struct Binding {
      T *object;
      std::uint64_t generation;
    };

    struct LayerBinding {
      std::shared_ptr<Layer> layer;
      JS::PersistentRootedObject wrapper;
      LayerBinding(JSContext *cx, const std::shared_ptr<Layer> &layer, JSObject *object)
        : layer(layer), wrapper(cx, object) {}
    };

    bool init_class();
    void release_bindings_after(std::uint64_t generation);
    bool bind_layer(const std::shared_ptr<Layer> &layer, JSObject *wrapper);
    bool bind_encoder(VideoEncoder *encoder, JSObject *wrapper);
    void forget_encoder(VideoEncoder *encoder);
    
    JsParser  *parser;
    JSContext *cx;
    JS::PersistentRootedObject obj;
#ifdef WITH_LUNASVG
    JS::PersistentRootedObject svg_node_prototype_;
    JS::PersistentRootedObject svg_text_prototype_;
#endif
    unsigned active_entries_ = 0;
    bool counted_ = false;
    std::atomic<bool> stop_requested_{false};
    ShowId show_id_ = 0;
    bool retiring_ = false;
    std::uint64_t binding_generation_ = 0;
    std::vector<Binding<OscController>> osc_receivers_;
    std::vector<Binding<ControllerListener>> controller_listeners_;
    std::map<Layer *, LayerBinding> layers_;
    std::map<VideoEncoder *, JS::PersistentRootedObject> encoders_;
    std::vector<std::shared_ptr<AudioCollector>> audio_collectors_;
#ifdef WITH_AUDIO
    std::vector<std::shared_ptr<JsBeatSource>> beat_sources_;
    bool has_live_source_ = false;
    void pump_beats();
    void release_beat_listeners_after(std::uint64_t generation);
#endif
    std::shared_ptr<void> picture_lifetime_ = std::make_shared<int>(0);
};

class JsParser {
    public:
	JsParser(Context *_env);
	~JsParser();
	Context *owner() const { return owner_; }
    // Synchronous. Raw JSAPI operations and the lifetime of stack roots
    // belong inside this callback. Calls already on the JS owner run inline.
    void with_owner(const std::function<void()> &work) const;
	int include(JSContext *cx, const char* jscript);
	///< include javascript libraries from known path (current or PREFIX)
	int open(const char* script_file);
    ShowId open_show(const char *script_file);
    bool unload_show(ShowId id);
    ShowId show_id(JSContext *cx) const;
    static constexpr ShowId max_show_id = (ShowId{1} << 53) - 1;
    bool own_layer(JSContext *cx, JS::HandleObject object, Layer *layer);
    JSObject *layer_object(JSContext *cx, Layer *layer, JSObject *parent);
    bool own_encoder(JSContext *cx, JSObject *object, VideoEncoder *encoder);
    bool own_audio_collector(JSContext *cx, const std::shared_ptr<AudioCollector> &collector);
    std::shared_ptr<AudioCollector> audio_collector(JSContext *cx, AudioCollector *collector) const;
	int use(JSContext *cx, JSObject *obj, const char* script_file);

	int parse(const char *command);
	void stop();
	void gc();
    std::size_t runtime_count() const;
    static size_t physical_context_count();
    void checkpoint();
#ifdef WITH_AUDIO
    void dispatch_live_beats();
#endif
    uint32_t next_random();
    void seed_random(uint32_t seed) { random_state_ = seed; }
    Controller *shared_controller(const char *category);
    void forget_controller(Controller *controller);
    ViewPort *shared_screen(const char *type);
    void forget_screen(ViewPort *screen);
    void release_bindings();
	char* readFile(FILE *file,int *len);
	int reset();

	bool branch_callback(JSContext* Context, JSScript* Script);

    // Legacy native aliases. Their realm lives until parser teardown.
	JSContext *global_context;
	JS::PersistentRootedObject global_object;
	JSRuntime *js_runtime;
    /** **/
    
    JsExecutionContext *global_runtime;
    // Top-level files only. The console is owned separately.
    Linklist<JsExecutionContext> runtimes;
    
 private:
    friend class Context;
    friend class JsRealmScope;
    std::shared_ptr<JSContext> physical_;
    size_t executions_ = 0;
    friend class JsExecutionContext;
    class EvaluationScope;
    Context *const owner_;
    std::unique_ptr<JsExecutionContext> console_;
    std::atomic<unsigned> evaluation_depth_{0};
    bool show_retirement_pending_ = false;
    bool reset_pending_ = false;
#ifdef WITH_AUDIO
    std::atomic<unsigned> live_beat_realms_{0};
    bool dispatching_beats_ = false;
    bool accepts_beat_callbacks() const;
#endif
    uint32_t random_state_ = 0;
    std::mutex interrupt_mutex_;
    JsExecutionContext *interrupt_target_ = nullptr;
    bool stop_next_ = false;

    std::map<std::string, std::unique_ptr<Controller>> shared_controllers_;
    std::map<std::string, std::unique_ptr<ViewPort>> shared_screens_;
    std::map<Layer *, std::weak_ptr<Layer>> script_layers_;
    bool init();
    void init_class(JSContext *cx, JSObject *obj);
    int open(const char *script_file, ShowId &id);
    int open(JSContext *cx, JSObject *obj, const char* script_file);
    int evaluate(JSContext *cx, JS::HandleObject obj, const char *name, const char *buf, unsigned int len);
    void settle_script_changes();
    void retire_shows();
    
};
class JsRealmScope {
public:
    explicit JsRealmScope(JsExecutionContext &execution);
    ~JsRealmScope();
    JsRealmScope(const JsRealmScope &) = delete;
private:
    JsExecutionContext &execution_;
    JsExecutionContext *previous_;
    JsExecutionContext *previous_target_;
    JSAutoRealm realm_;
};
#endif

#endif
