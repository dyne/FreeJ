#include "render.h"
#include <algorithm>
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
  }
  return final;
}

volatile std::sig_atomic_t interrupted=0;
void interrupt(int) { interrupted=1; }
struct Signals {
  struct sigaction old_int{},old_term{};
  Signals() {
    interrupted=0;
    struct sigaction action{}; action.sa_handler=interrupt; sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT,&action,&old_int)<0) io_error("install interrupt handler");
    if (sigaction(SIGTERM,&action,&old_term)<0) { sigaction(SIGINT,&old_int,nullptr); io_error("install termination handler"); }
  }
  ~Signals() { sigaction(SIGINT,&old_int,nullptr); sigaction(SIGTERM,&old_term,nullptr); }
};
}

Json render(const Project &p,const std::filesystem::path &output,const std::function<bool()> &cancelled) {
  const auto *video_codec=avcodec_find_encoder(AV_CODEC_ID_FFV1);
  const auto *audio_codec=avcodec_find_encoder(AV_CODEC_ID_PCM_F32LE);
  if (!video_codec || (p.audio_stream>=0 && !audio_codec) || !av_guess_format("matroska",nullptr,nullptr))
    throw Error("unavailable_capability","/output","this SDK lacks the Matroska/FFV1/PCM reference export capability");
  auto final=destination(p,output);
  const auto &source=p.source.streams[p.video_stream];
  if (number(source.at("width"))!=p.width || number(source.at("height"))!=p.height)
    throw Error("unavailable_capability","/canvas","reference extraction requires the source dimensions");
  const auto &aspect=source.at("sample_aspect");
  if ((number(aspect.at("num"))>0 && number(aspect.at("num"))!=number(aspect.at("den"))) ||
      (!source.at("rotation_degrees").null() && std::get<double>(source.at("rotation_degrees").value)!=0))
    throw Error("unavailable_capability","/canvas","reference extraction requires square pixels without rotation");
  auto format=av_get_pix_fmt(text(source.at("pixel_format")).c_str());
  const auto *description=av_pix_fmt_desc_get(format);
  if (!description || description->comp[0].depth>8 ||
      text(source.at("color").at("transfer"))=="smpte2084" || text(source.at("color").at("transfer"))=="arib-std-b67")
    throw Error("unavailable_capability","/assets/0/path","reference extraction supports 8-bit SDR sources");
  const AVRational clock=reference_clock(p);
  auto last=p.resolve(p.output_count()-1);
  if ((last.end-last.begin)<Rational(1,1000))
    throw Error("unavailable_capability","/clips/0/range","final picture interval is shorter than the Matroska timestamp precision");
  AudioData audio;
  int channels=0;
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
  if (p.audio_stream>=0) {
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
  std::int64_t next_sample=0;
  std::size_t block_index=0;
  const auto absolute_first=ceiling((p.begin-p.audio_origin)*Rational(p.sample_rate));
  auto emit_audio=[&](std::int64_t target) {
    if (!sound.context) return;
    while (next_sample<target) {
      cancellation(cancelled);
      pcm->format=AV_SAMPLE_FMT_FLT; pcm->sample_rate=p.sample_rate;
      checked(av_channel_layout_copy(&pcm->ch_layout,&sound.context->ch_layout),"copy reference channel layout");
      pcm->nb_samples=int(std::min<std::int64_t>(4096,target-next_sample));
      checked(av_frame_get_buffer(pcm.get(),0),"allocate reference PCM");
      auto *samples=reinterpret_cast<float *>(pcm->data[0]);
      std::fill(samples,samples+std::size_t(pcm->nb_samples)*channels,0.0f);
      const auto end=next_sample+pcm->nb_samples;
      while (block_index<audio.blocks.size()) {
        const auto &block=audio.blocks[block_index];
        if (block.channels!=channels || block.sample_rate!=p.sample_rate)
          throw Error("unavailable_capability","/audio","source PCM geometry changed during extraction");
        auto source_first=ceiling((block.begin-p.audio_origin)*Rational(p.sample_rate))-absolute_first;
        auto source_end=source_first+block.count();
        if (end<=source_first) break;
        auto begin=std::max(next_sample,source_first),finish=std::min(end,source_end);
        if (begin<finish) std::copy(block.samples.begin()+(begin-source_first)*channels,
            block.samples.begin()+(finish-source_first)*channels,samples+(begin-next_sample)*channels);
        if (end<source_end) break;
        ++block_index;
      }
      pcm->pts=next_sample; pcm->duration=pcm->nb_samples;
      sound.write(mux.context,pcm.get());
      next_sample=end; av_frame_unref(pcm.get());
    }
  };
  std::int64_t last_source=-1;
  VideoPicture picture;
  for (std::int64_t n=0;n<p.output_count();++n) {
    cancellation(cancelled);
    auto tick=p.resolve(n);
    if (tick.source_index!=last_source) {
      picture=read_picture(p.source.path,p.video_stream,p.frames,tick.source_index);
      last_source=tick.source_index;
    }
    if (picture.width!=p.width || picture.height!=p.height)
      throw Error("unavailable_capability","/canvas","source dimensions changed during extraction");
    checked(av_frame_make_writable(frame.get()),"prepare reference picture");
    for (int y=0;y<p.height;++y) for (int x=0;x<p.width;++x) {
      auto *out=frame->data[0]+y*frame->linesize[0]+x*4;
      const auto *in=picture.rgb.data()+(std::size_t(y)*p.width+x)*3;
      out[0]=in[2]; out[1]=in[1]; out[2]=in[0]; out[3]=0;
    }
    auto pts=tick.begin*Rational(clock.den),duration=(tick.end-tick.begin)*Rational(clock.den);
    if (pts.den!=1 || duration.den!=1) throw Error("unavailable_capability","/cadence","encoder clock cannot represent this output interval");
    frame->pts=pts.num; frame->duration=duration.num;
    video.write(mux.context,frame.get());
    emit_audio(tick.end_sample);
  }
  video.write(mux.context,nullptr);
  if (sound.context) {
    emit_audio(p.sample_at(p.finish-p.begin));
    sound.write(mux.context,nullptr);
  }
  cancellation(cancelled);
  checked(av_write_trailer(mux.context),"drain reference muxer");
  checked(avio_closep(&mux.context->pb),"close reference output");
  if (inspect(p.source.path).digest!=p.source.digest)
    throw Error("media_error","/assets/0/path","source changed during extraction; destination preserved");
  cancellation(cancelled);
  Json result=Json::Object{{"ok",true},{"version",1},{"output",final.string()},
      {"container","matroska"},{"video_codec","ffv1"},{"pixel_format","bgr0"},
      {"audio_codec",p.audio_stream<0 ? Json() : Json("pcm_f32le")},
      {"frames",p.output_count()},{"samples",p.audio_stream<0 ? Json(0) : Json(p.sample_at(p.finish-p.begin))},
      {"duration",(p.finish-p.begin).json()},{"timestamp_quantum",Rational(1,1000).json()},
      {"source_sha256",p.source.digest}};
  cancellation(cancelled);
  pending.publish(cancelled);
  return result;
}

Json render_command(const Project &project,const std::filesystem::path &output) {
  Signals signals;
  return render(project,output,[]{ return interrupted!=0; });
}
}
