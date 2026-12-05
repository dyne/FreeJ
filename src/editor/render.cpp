#include "render.h"
#include "../engine/composition_tick.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <unistd.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
}

namespace freej_edit {
namespace {
[[noreturn]] void io_error(const char *operation) {
  throw Error("output_error","/output",std::string(operation)+": "+std::strerror(errno));
}
void checked(int status,const char *operation) {
  if (status>=0) return;
  char text[AV_ERROR_MAX_STRING_SIZE]; av_strerror(status,text,sizeof(text));
  throw Error("output_error","/output",std::string(operation)+": "+text);
}
void cancellation(const std::function<bool()> &cancelled) {
  if (cancelled && cancelled()) throw Error("interrupted","/output","render interrupted; previous destination preserved");
}
struct PublicationSignals {
  sigset_t previous{}, signals{};
  PublicationSignals() {
    sigemptyset(&signals); sigaddset(&signals,SIGINT); sigaddset(&signals,SIGTERM);
    if (sigprocmask(SIG_BLOCK,&signals,&previous)<0) io_error("protect output publication");
  }
  ~PublicationSignals() { sigprocmask(SIG_SETMASK,&previous,nullptr); }
  bool pending() const {
    sigset_t waiting{};
    if (sigpending(&waiting)<0) io_error("check output publication interruption");
    return sigismember(&waiting,SIGINT)==1 || sigismember(&waiting,SIGTERM)==1;
  }
};
struct PendingFile {
  std::filesystem::path final,temp;
  explicit PendingFile(std::filesystem::path destination) : final(std::move(destination)) {
    auto pattern=(final.parent_path()/("."+final.filename().string()+".freej-XXXXXX")).string();
    std::vector<char> name(pattern.begin(),pattern.end()); name.push_back(0);
    int fd=mkstemp(name.data());
    if (fd<0) io_error("create sibling temporary file");
    temp=name.data();
    if (::close(fd)<0) { auto saved=errno; ::unlink(temp.c_str()); errno=saved; io_error("close reserved temporary file"); }
  }
  ~PendingFile() { if (!temp.empty()) ::unlink(temp.c_str()); }
  void publish(const std::function<bool()> &cancelled) {
    int fd=::open(temp.c_str(),O_RDONLY|O_CLOEXEC);
    if (fd<0) io_error("open completed temporary file");
    if (::fsync(fd)<0) { auto saved=errno; ::close(fd); errno=saved; io_error("flush completed output"); }
    if (::close(fd)<0) io_error("close completed output");
    // Sync and close may block while a cancellation arrives. Admit publication
    // only after both finish. Signals received after this final decision are
    // deferred across rename: rename is the atomic publication point, and a
    // committed delivery cannot subsequently be reported as rolled back.
    PublicationSignals signals;
    cancellation(cancelled);
    if (signals.pending()) cancellation([] { return true; });
    if (::rename(temp.c_str(),final.c_str())<0) io_error("publish completed output");
    temp.clear();
  }
};
struct Output {
  AVFormatContext *context=nullptr;
  ~Output() {
    if (context) {
      if (context->pb) avio_closep(&context->pb);
      avformat_free_context(context);
    }
  }
};
template<typename T,void (*Release)(T **)>
struct Releaser { void operator()(T *value) const { Release(&value); } };
using Codec=std::unique_ptr<AVCodecContext,Releaser<AVCodecContext,avcodec_free_context>>;
using Frame=std::unique_ptr<AVFrame,Releaser<AVFrame,av_frame_free>>;
using Packet=std::unique_ptr<AVPacket,Releaser<AVPacket,av_packet_free>>;

struct Encoder {
  Codec context;
  AVStream *stream=nullptr;
  Packet packet{av_packet_alloc()};
  std::map<std::int64_t,std::int64_t> durations;
  void write(AVFormatContext *output,AVFrame *frame) {
    if (frame) durations.emplace(frame->pts,frame->duration);
    checked(avcodec_send_frame(context.get(),frame),frame ? "send reference frame" : "drain reference encoder");
    int status;
    while ((status=avcodec_receive_packet(context.get(),packet.get()))>=0) {
      // FFV1 can replace a clipped frame duration with nominal cadence.
      // Preserve the evaluator's interval independently of codec defaults.
      auto duration=durations.find(packet->pts);
      if (duration==durations.end()) throw Error("output_error","/output","encoder packet has no matching resolved interval");
      packet->duration=duration->second; durations.erase(duration);
      av_packet_rescale_ts(packet.get(),context->time_base,stream->time_base);
      packet->stream_index=stream->index;
      checked(av_interleaved_write_frame(output,packet.get()),"write reference packet");
      av_packet_unref(packet.get());
    }
    if (status!=AVERROR(EAGAIN) && status!=AVERROR_EOF) checked(status,"receive reference packet");
    if (!frame && status!=AVERROR_EOF)
      throw Error("output_error","/output","reference encoder did not finish draining");
    if (!frame && !durations.empty()) throw Error("output_error","/output","reference encoder dropped a resolved interval");
  }
};
std::string text(const Json &value) { return std::get<std::string>(value.value); }
std::int64_t number(const Json &value) { return std::get<std::int64_t>(value.value); }

AVRational reference_clock(const Project &p) {
  auto den=(p.finish-p.begin).den;
  auto factor=den/std::gcd(den,p.cadence.num);
  if (p.cadence.num>std::numeric_limits<int>::max()/factor || p.cadence.den>std::numeric_limits<int>::max())
    throw Error("unavailable_capability","/cadence","reference encoder clock exceeds its supported rational precision");
  return {1,int(p.cadence.num*factor)};
}

std::filesystem::path destination(const Project &p,const std::filesystem::path &output) {
  if (output.empty() || output.filename().empty()) throw Error("invalid_request","/output","expected an output filename");
  std::error_code ec;
  auto final=std::filesystem::absolute(output);
  if (!std::filesystem::is_directory(final.parent_path(),ec))
    throw Error("output_error","/output","output parent directory does not exist");
  final=std::filesystem::canonical(final.parent_path())/final.filename();
  const auto status=std::filesystem::symlink_status(final,ec);
  if (std::filesystem::exists(status)) {
    if (!std::filesystem::is_regular_file(status))
      throw Error("invalid_request","/output","existing destination must be a regular file, without a symlink");
    if (std::filesystem::equivalent(final,p.source.path,ec) ||
        std::filesystem::equivalent(final,p.project_path,ec))
      throw Error("invalid_request","/output","output must not replace the source asset or saved project");
    for (const auto &clip:p.clips) if (std::filesystem::equivalent(final,clip.source.path,ec))
      throw Error("invalid_request","/output","output must not replace a sequence source asset");
    for (const auto &title:p.titles) if (std::filesystem::equivalent(final,title.font,ec))
      throw Error("invalid_request","/output","output must not replace a pinned font asset");
    for (const auto &effect:p.effects) if (std::get<std::string>(effect.descriptor.at("provider_id").value)=="frei0r.directory" &&
        std::filesystem::equivalent(final,std::get<std::string>(effect.descriptor.at("registration").value),ec))
      throw Error("invalid_request","/output","output must not replace an effect dependency");
  }
  return final;
}

class ProjectSource final : public freej_engine::CompositionSource {
public:
  ProjectSource(const Project &project,std::shared_ptr<const AudioData> audio)
    : project_(project),audio_(std::move(audio)) {
    if (project_.audio_stream>=0) channels_=int(number(project_.source.streams[project_.audio_stream].at("channels")));
  }
  freej_engine::SourceSnapshot resolve(const freej_engine::CompositionRequest &request) override {
    auto frame=project_.resolve(request.frame);
    return {frame.source_index,frame.source_time,{}};
  }
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &,
                                 const freej_engine::SourceSnapshot &snapshot) override {
    return produce(snapshot,{});
  }
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &,
                                 const freej_engine::SourceSnapshot &snapshot,
                                 const freej_engine::Preparation &control) override {
    control.checkpoint();
    try {
      auto result=produce(snapshot,[&] { return control.cancelled(); });
      control.checkpoint(); return result;
    } catch (...) { control.checkpoint(); throw; }
  }
  void reset(const freej_engine::Preparation &control) override {
    control.checkpoint(); last_source_=-1; picture_={};
  }
  freej_engine::PreparedAudio audio(const freej_engine::CompositionRequest &request,
      const freej_engine::SourceSnapshot &,const freej_engine::Preparation &control) override {
    if (!audio_ || !channels_) return {};
    freej_engine::PreparedAudio result;
    result.channels=channels_;
    auto count=request.end_sample-request.first_sample;
    if (std::uint64_t(count)>std::numeric_limits<std::size_t>::max()/channels_)
      throw Error("unavailable_capability","/audio","requested PCM exceeds addressable storage");
    result.samples.resize(std::size_t(count)*channels_,0.0f);
    const auto origin=ceiling((project_.begin-project_.audio_origin)*Rational(project_.sample_rate));
    for (const auto &block:audio_->blocks) {
      control.checkpoint();
      if (block.channels!=channels_ || block.sample_rate!=project_.sample_rate)
        throw Error("unavailable_capability","/audio","source PCM geometry changed during extraction");
      auto first=ceiling((block.begin-project_.audio_origin)*Rational(project_.sample_rate))-origin;
      auto begin=std::max(request.first_sample,first),end=std::min(request.end_sample,first+block.count());
      if (begin<end) std::copy(block.samples.begin()+(begin-first)*channels_,block.samples.begin()+(end-first)*channels_,
          result.samples.begin()+(begin-request.first_sample)*channels_);
      if (request.end_sample<=first) break;
    }
    return result;
  }
private:
  freej_engine::FrameLease produce(const freej_engine::SourceSnapshot &snapshot,
                                 const std::function<bool()> &cancelled) {
    if (snapshot.frame!=last_source_) {
      picture_=read_picture(project_.source.path,project_.video_stream,project_.frames,snapshot.frame,false,cancelled);
      last_source_=snapshot.frame;
    }
    if (picture_.width!=project_.width || picture_.height!=project_.height)
      throw Error("unavailable_capability","/canvas","source dimensions changed during extraction");
    auto result=std::make_shared<freej_engine::Frame>();
    result->layout={unsigned(picture_.width),unsigned(picture_.height),std::size_t(picture_.width)*4,
                   freej_engine::FrameFormat::rgba32};
    result->pixels.resize(std::size_t(picture_.width)*picture_.height);
    for (std::size_t i=0;i<result->pixels.size();++i)
      result->pixels[i]=0xff000000u|(std::uint32_t(picture_.rgb[i*3])<<16)|
          (std::uint32_t(picture_.rgb[i*3+1])<<8)|picture_.rgb[i*3+2];
    return result;
  }
  const Project &project_;
  std::int64_t last_source_=-1;
  VideoPicture picture_;
  std::shared_ptr<const AudioData> audio_;
  int channels_=0;
};

static_assert(std::atomic<std::sig_atomic_t>::is_always_lock_free);
std::atomic<std::sig_atomic_t> interrupted{0};
void interrupt(int) { interrupted.store(1,std::memory_order_relaxed); }
struct Signals {
  struct sigaction old_int{},old_term{};
  Signals() {
    interrupted.store(0,std::memory_order_relaxed);
    struct sigaction action{}; action.sa_handler=interrupt; sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT,&action,&old_int)<0) io_error("install interrupt handler");
    if (sigaction(SIGTERM,&action,&old_term)<0) { sigaction(SIGINT,&old_int,nullptr); io_error("install termination handler"); }
  }
  ~Signals() { sigaction(SIGINT,&old_int,nullptr); sigaction(SIGTERM,&old_term,nullptr); }
};
}

std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project) {
  if (project.sequence) return effect_source(project,title_source(project,sequence_source(project)));
  auto audio=std::make_shared<AudioData>();
  if (project.audio_stream>=0) *audio=read_audio(project.source.path,project.audio_stream,project.begin,project.finish);
  return project_source(project,std::move(audio));
}
std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project,std::shared_ptr<const AudioData> audio) {
  if (project.sequence) return effect_source(project,title_source(project,sequence_source(project)));
  return effect_source(project,title_source(project,std::make_shared<ProjectSource>(project,std::move(audio))));
}

Json render(const Project &p,const std::filesystem::path &output,const std::function<bool()> &cancelled) {
  return render_range(p,output,0,p.output_count(),cancelled);
}
Json render_range(const Project &p,const std::filesystem::path &output,std::int64_t first,std::int64_t end,
                  const std::function<bool()> &cancelled) {
  if (first<0 || end<=first || p.output_count()<end)
    throw Error("invalid_request","/frames","render interval is outside the project");
  const auto initial=p.request(first),last=p.request(end-1);
  const bool has_audio=p.sequence ? p.audio_channels>0 : p.audio_stream>=0;
  const auto *video_codec=avcodec_find_encoder(AV_CODEC_ID_FFV1);
  const auto *audio_codec=avcodec_find_encoder(AV_CODEC_ID_PCM_F32LE);
  if (!video_codec || (has_audio && !audio_codec) || !av_guess_format("matroska",nullptr,nullptr))
    throw Error("unavailable_capability","/output","this SDK lacks the Matroska/FFV1/PCM reference export capability");
  auto final=destination(p,output);
  const auto &source=p.source.streams[p.video_stream];
  if (!p.sequence && (number(source.at("width"))!=p.width || number(source.at("height"))!=p.height))
    throw Error("unavailable_capability","/canvas","reference extraction requires the source dimensions");
  const auto &aspect=source.at("sample_aspect");
  if (!p.sequence && ((number(aspect.at("num"))>0 && number(aspect.at("num"))!=number(aspect.at("den"))) ||
      (!source.at("rotation_degrees").null() && std::get<double>(source.at("rotation_degrees").value)!=0)))
    throw Error("unavailable_capability","/canvas","reference extraction requires square pixels without rotation");
  auto format=av_get_pix_fmt(text(source.at("pixel_format")).c_str());
  const auto *description=av_pix_fmt_desc_get(format);
  if (!description || description->comp[0].depth>8 ||
      text(source.at("color").at("transfer"))=="smpte2084" || text(source.at("color").at("transfer"))=="arib-std-b67")
    throw Error("unavailable_capability","/assets/0/path","reference extraction supports 8-bit SDR sources");
  const AVRational clock=reference_clock(p);
  if ((last.end-last.begin)<Rational(1,1000))
    throw Error("unavailable_capability","/clips/0/range","final picture interval is shorter than the Matroska timestamp precision");
  AudioData audio;
  int channels=p.sequence ? p.audio_channels : 0;
  if (p.audio_stream>=0) {
    const auto &stream=p.source.streams[p.audio_stream];
    if (number(stream.at("sample_rate"))!=p.sample_rate)
      throw Error("unavailable_capability","/audio/sample_rate","reference extraction currently requires the source sample rate");
    channels=int(number(stream.at("channels")));
    if (channels<1 || channels>8 || p.sample_at(p.finish-p.begin)==0)
      throw Error("unavailable_capability","/audio","reference extraction requires 1..8 channels and a nonempty sample interval");
    audio=read_audio(p.source.path,p.audio_stream,p.begin,p.finish);
  }
  cancellation(cancelled);
  PendingFile pending(final);
  Output mux;
  checked(avformat_alloc_output_context2(&mux.context,nullptr,"matroska",pending.temp.c_str()),"allocate reference muxer");
  if (!mux.context) throw std::bad_alloc();
  mux.context->flags|=AVFMT_FLAG_BITEXACT;
  Encoder video;
  video.context.reset(avcodec_alloc_context3(video_codec));
  if (!video.context || !video.packet) throw std::bad_alloc();
  video.stream=avformat_new_stream(mux.context,nullptr);
  if (!video.stream) throw std::bad_alloc();
  auto *vc=video.context.get();
  vc->width=p.width; vc->height=p.height; vc->pix_fmt=AV_PIX_FMT_BGR0;
  vc->time_base=clock; vc->framerate={int(p.cadence.num),int(p.cadence.den)};
  vc->sample_aspect_ratio={1,1}; vc->color_range=AVCOL_RANGE_JPEG; vc->colorspace=AVCOL_SPC_RGB;
  vc->color_primaries=static_cast<AVColorPrimaries>(av_color_primaries_from_name(text(source.at("color").at("primaries")).c_str()));
  vc->color_trc=static_cast<AVColorTransferCharacteristic>(av_color_transfer_from_name(text(source.at("color").at("transfer")).c_str()));
  if (int(vc->color_primaries)<0) vc->color_primaries=AVCOL_PRI_UNSPECIFIED;
  if (int(vc->color_trc)<0) vc->color_trc=AVCOL_TRC_UNSPECIFIED;
  vc->thread_count=1; vc->level=3; vc->flags|=AV_CODEC_FLAG_BITEXACT;
  if (mux.context->oformat->flags&AVFMT_GLOBALHEADER) vc->flags|=AV_CODEC_FLAG_GLOBAL_HEADER;
  checked(avcodec_open2(vc,video_codec,nullptr),"open FFV1 encoder");
  video.stream->time_base=vc->time_base; video.stream->avg_frame_rate=vc->framerate;
  checked(avcodec_parameters_from_context(video.stream->codecpar,vc),"copy FFV1 parameters");
  Encoder sound;
  if (has_audio) {
    sound.context.reset(avcodec_alloc_context3(audio_codec));
    if (!sound.context || !sound.packet) throw std::bad_alloc();
    sound.stream=avformat_new_stream(mux.context,nullptr);
    if (!sound.stream) throw std::bad_alloc();
    auto *ac=sound.context.get();
    ac->time_base={1,p.sample_rate}; ac->sample_rate=p.sample_rate; ac->sample_fmt=AV_SAMPLE_FMT_FLT;
    av_channel_layout_default(&ac->ch_layout,channels);
    ac->flags|=AV_CODEC_FLAG_BITEXACT;
    if (mux.context->oformat->flags&AVFMT_GLOBALHEADER) ac->flags|=AV_CODEC_FLAG_GLOBAL_HEADER;
    checked(avcodec_open2(ac,audio_codec,nullptr),"open PCM encoder");
    sound.stream->time_base=ac->time_base;
    checked(avcodec_parameters_from_context(sound.stream->codecpar,ac),"copy PCM parameters");
  }
  checked(avio_open(&mux.context->pb,pending.temp.c_str(),AVIO_FLAG_WRITE),"open reference temporary output");
  checked(avformat_write_header(mux.context,nullptr),"write reference header");
  Frame frame(av_frame_alloc());
  if (!frame) throw std::bad_alloc();
  frame->format=vc->pix_fmt; frame->width=vc->width; frame->height=vc->height;
  frame->color_range=vc->color_range; frame->colorspace=vc->colorspace;
  frame->color_primaries=vc->color_primaries; frame->color_trc=vc->color_trc;
  checked(av_frame_get_buffer(frame.get(),32),"allocate reference picture");
  Frame pcm(av_frame_alloc());
  if (!pcm) throw std::bad_alloc();
  std::int64_t next_sample=initial.first_sample;
  auto emit_audio=[&](const freej_engine::CompletedComposition &tick) {
    if (!sound.context) return;
    if (next_sample!=tick.request.first_sample || tick.audio.channels!=channels)
      throw Error("output_error","/audio","completed composition has a discontinuous PCM span");
    const auto target=tick.request.end_sample;
    while (next_sample<target) {
      cancellation(cancelled);
      pcm->format=AV_SAMPLE_FMT_FLT; pcm->sample_rate=p.sample_rate;
      checked(av_channel_layout_copy(&pcm->ch_layout,&sound.context->ch_layout),"copy reference channel layout");
      pcm->nb_samples=int(std::min<std::int64_t>(4096,target-next_sample));
      checked(av_frame_get_buffer(pcm.get(),0),"allocate reference PCM");
      auto *samples=reinterpret_cast<float *>(pcm->data[0]);
      const auto end=next_sample+pcm->nb_samples;
      std::copy(tick.audio.samples.begin()+(next_sample-tick.request.first_sample)*channels,
          tick.audio.samples.begin()+(end-tick.request.first_sample)*channels,samples);
      pcm->pts=next_sample-initial.first_sample; pcm->duration=pcm->nb_samples;
      sound.write(mux.context,pcm.get());
      next_sample=end; av_frame_unref(pcm.get());
    }
  };
  freej_engine::CompositionOptions scheduling;
  scheduling.workers=4; scheduling.interrupted=cancelled;
  scheduling.request_at=[&](std::int64_t n,const auto &r) { return p.request(n,r.epoch); };
  freej_engine::CompositionClock composition({project_source(p,std::make_shared<const AudioData>(std::move(audio)))},
      {{unsigned(p.width),unsigned(p.height),{0}}},scheduling);
  for (std::int64_t n=first;n<end;++n) {
    cancellation(cancelled);
    freej_engine::CompositionLease completed;
    try { completed=composition.evaluate(p.request(n)); }
    catch (const freej_engine::CompositionFailure &failure) {
      throw Error(failure.code==freej_engine::CompositionError::cancelled ? "interrupted" : "output_error","/output",failure.what());
    }
    const auto &tick=completed->request;
    const auto &picture=*completed->views.front();
    cancellation(cancelled);
    checked(av_frame_make_writable(frame.get()),"prepare reference picture");
    for (int y=0;y<p.height;++y) for (int x=0;x<p.width;++x) {
      auto *out=frame->data[0]+y*frame->linesize[0]+x*4;
      auto in=picture.pixels[std::size_t(y)*p.width+x];
      out[0]=in&255; out[1]=(in>>8)&255; out[2]=(in>>16)&255; out[3]=0;
    }
    auto pts=(tick.begin-initial.begin)*Rational(clock.den),duration=(tick.end-tick.begin)*Rational(clock.den);
    if (pts.den!=1 || duration.den!=1) throw Error("unavailable_capability","/cadence","encoder clock cannot represent this output interval");
    frame->pts=pts.num; frame->duration=duration.num;
    video.write(mux.context,frame.get());
    emit_audio(*completed);
  }
  video.write(mux.context,nullptr);
  if (sound.context) {
    if (next_sample!=last.end_sample) throw Error("output_error","/audio","composition omitted final PCM samples");
    sound.write(mux.context,nullptr);
  }
  cancellation(cancelled);
  checked(av_write_trailer(mux.context),"drain reference muxer");
  checked(avio_closep(&mux.context->pb),"close reference output");
  if (inspect(p.source.path).digest!=p.source.digest)
    throw Error("media_error","/assets/0/path","source changed during extraction; destination preserved");
  for (const auto &clip:p.clips) if (inspect(clip.source.path).digest!=clip.source.digest)
    throw Error("media_error","/assets","sequence source changed during extraction; destination preserved");
  cancellation(cancelled);
  Json result=Json::Object{{"ok",true},{"version",p.sequence ? 2 : 1},{"output",final.string()},
      {"scheduler","timeline"},
      {"container","matroska"},{"video_codec","ffv1"},{"pixel_format","bgr0"},
      {"audio_codec",has_audio ? Json("pcm_f32le") : Json()},
      {"frames",end-first},{"samples",has_audio ? Json(last.end_sample-initial.first_sample) : Json(0)},
      {"first_frame",first},{"end_frame",end},{"first_sample",initial.first_sample},{"end_sample",last.end_sample},
      {"duration",(last.end-initial.begin).json()},{"timestamp_quantum",Rational(1,1000).json()},
      {"source_sha256",p.source.digest}};
  if (p.sequence) std::get<Json::Object>(result.value)["sources"]=sequence_report(p).at("resolved").at("sources");
  cancellation(cancelled);
  pending.publish(cancelled);
  return result;
}

Json render_command(const Project &project,const std::filesystem::path &output) {
  Signals signals;
  return render(project,output,[]{ return interrupted.load(std::memory_order_relaxed)!=0; });
}
Json preview_command(const Project &project,const std::filesystem::path &output,const std::string &cut,std::int64_t context) {
  Signals signals;
  return preview(project,output,cut,context,[]{ return interrupted.load(std::memory_order_relaxed)!=0; });
}
Json preview_edge_command(const Project &project,const std::filesystem::path &output,const std::string &cut,
                          std::int64_t context,const std::string &edge) {
  Signals signals;
  return preview_edge(project,output,cut,context,[]{ return interrupted.load(std::memory_order_relaxed)!=0; },edge);
}
}
