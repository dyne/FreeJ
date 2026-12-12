#pragma once
#include <config.h>
#ifdef FREEJ_WITH_BLENDER
#include <layer.h>
#include <blender_types.h>
#include <chrono>
#include <functional>

struct BlenderLayerTestAccess;
#if defined(__GNUC__)
class __attribute__((visibility("default"))) BlenderLayer : public Layer {
#else
class BlenderLayer : public Layer {
#endif
public:
    using Clock=std::chrono::steady_clock;
    using Now=std::function<Clock::time_point()>;
    struct FrameInfo {
        std::uint64_t epoch{}, revision{}, scene{}, request{};
        unsigned width{},height{};
        double seconds{}, readback_ms{}, end_to_end_ms{}, render_ms{};
    };
    struct Statistics {
        std::uint64_t requested{}, rendered{}, published{}, coalesced{}, stale{}, repeated{};
    };
    explicit BlenderLayer(Now now=Clock::now, bool allow_software=false);
    ~BlenderLayer() override;
    bool init(int width=0,int height=0,int bpp=32) override;
    bool open(const char*) override;
    void close() override;
    bool resize(unsigned width,unsigned height); // exact new-size publication
    std::vector<freej::blender::Part> parts() const;
    std::vector<freej::blender::Clip> clips() const;
    std::vector<freej::blender::CameraDefinition> cameras() const;
    bool selectClip(freej::blender::Handle);
    bool selectClip(const std::string&);
    bool selectCamera(std::optional<freej::blender::Handle>);
    bool setControls(freej::blender::Handle,const freej::blender::PartControls&);
    std::optional<freej::blender::PartControls> controls(freej::blender::Handle) const;
    bool clearControls(freej::blender::Handle);
    void play();
    void pause();
    void setLoop(bool);
    bool playing() const;
    double playhead() const;
    // Seconds; returns only after this timeline is filtered and published, or
    // false with cancellation/error if superseded by seek/open/resize/close.
    bool seek(double seconds);
    FrameInfo frameInfo() const;
    Statistics statistics() const;
    std::string lastError() const;
    std::string rendererName() const;
private:
    friend struct BlenderLayerTestAccess;
#if defined(__GNUC__)
    struct __attribute__((visibility("hidden"))) State;
#else
    struct State;
#endif
    std::unique_ptr<State> state_;
    void requestLive();
    void publishReady();
    void *feed() override;
    void thread_loop() override;
};
void register_blender_layer();
#endif
