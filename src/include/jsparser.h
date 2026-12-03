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
#include <jsapi.h> // spidermonkey header
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

class OscController;
class ControllerListener;

using ShowId = std::uint64_t;

// Legacy single-engine observation hook (including the native replay observer).
// Borrowed pointer to the last initialized engine, cleared when that engine retires.
// Script bindings resolve their owner through the active JSContext.
extern Context *global_environment;

void js_debug_property(JSContext *cx, jsval val);
void js_debug_argument(JSContext *cx, jsval val);

// The runtime, context and global object owned by one realm.
class JsExecutionContext : public Entry {
    friend class JsParser;
    friend class OscController;
    friend class Controller;
    friend class ControllerListener;
    friend class VideoEncoder;
public:
    JsExecutionContext(JsParser *jsParser);
    ~JsExecutionContext();
private:
    template <class T>
    struct Binding {
      T *object;
      std::uint64_t generation;
    };

    struct LayerBinding {
      std::shared_ptr<Layer> layer;
      JSObject *wrapper;
    };

    bool init_class();
    void gc();
    void release_bindings_after(std::uint64_t generation);
    bool bind_layer(const std::shared_ptr<Layer> &layer, JSObject *wrapper);
    bool bind_encoder(VideoEncoder *encoder, JSObject *wrapper);
    void forget_encoder(VideoEncoder *encoder);
    
    JsParser  *parser;
    JSContext *cx;
    JSRuntime *rt;
    JSObject  *obj; // the global object
    ShowId show_id_ = 0;
    bool retiring_ = false;
    std::uint64_t binding_generation_ = 0;
    std::vector<Binding<OscController>> osc_receivers_;
    std::vector<Binding<ControllerListener>> controller_listeners_;
    std::map<Layer *, LayerBinding> layers_;
    std::map<VideoEncoder *, JSObject *> encoders_;
    std::vector<std::shared_ptr<AudioCollector>> audio_collectors_;
};

class JsParser {
    public:
	JsParser(Context *_env);
	~JsParser();
	Context *owner() const { return owner_; }
	int include(JSContext *cx, const char* jscript);
	///< include javascript libraries from known path (current or PREFIX)
	int open(const char* script_file);
    ShowId open_show(const char *script_file);
    bool unload_show(ShowId id);
    ShowId show_id(JSContext *cx) const;
    static constexpr ShowId max_show_id = (ShowId{1} << 53) - 1;
    bool own_layer(JSContext *cx, JSObject *object, Layer *layer);
    JSObject *layer_object(JSContext *cx, Layer *layer, JSObject *parent);
    bool own_encoder(JSContext *cx, JSObject *object, VideoEncoder *encoder);
    bool own_audio_collector(JSContext *cx, const std::shared_ptr<AudioCollector> &collector);
    std::shared_ptr<AudioCollector> audio_collector(JSContext *cx, AudioCollector *collector) const;
	int use(JSContext *cx, JSObject *obj, const char* script_file);

	int parse(const char *command);
	void stop();
	void gc();
    std::size_t runtime_count() const;
    uint32_t next_random();
    void seed_random(uint32_t seed) { random_state_ = seed; }
    Controller *shared_controller(const char *category);
    void forget_controller(Controller *controller);
    ViewPort *shared_screen(const char *type);
    void forget_screen(ViewPort *screen);
    void release_bindings();
	char* readFile(FILE *file,int *len);
	int reset();

	JSBool branch_callback(JSContext* Context, JSScript* Script);

    // Legacy native aliases. Their realm lives until parser teardown.
	JSContext *global_context;
	JSObject *global_object;
	JSRuntime *js_runtime;
    /** **/
    
    JsExecutionContext *global_runtime;
    // Top-level files only. The console is owned separately.
    Linklist<JsExecutionContext> runtimes;
    
 private:
    friend class Context;
    friend class JsExecutionContext;
    class EvaluationScope;
    Context *const owner_;
    std::unique_ptr<JsExecutionContext> console_;
    std::atomic<unsigned> evaluation_depth_{0};
    bool show_retirement_pending_ = false;
    bool reset_pending_ = false;
    uint32_t random_state_ = 0;
    std::atomic<bool> stop_requested_{false};
    mutable std::mutex contexts_mutex_;
    std::vector<JSContext *> contexts_;
    std::map<std::string, std::unique_ptr<Controller>> shared_controllers_;
    std::map<std::string, std::unique_ptr<ViewPort>> shared_screens_;
    std::map<Layer *, std::weak_ptr<Layer>> script_layers_;
    bool init();
    void init_class(JSContext *cx, JSObject *obj);
    int open(const char *script_file, ShowId &id);
    int open(JSContext *cx, JSObject *obj, const char* script_file);
    int evaluate(JSContext *cx, JSObject *obj, const char *name, const char *buf, unsigned int len);
    void settle_script_changes();
    void retire_shows();
    
};
#endif

#endif
