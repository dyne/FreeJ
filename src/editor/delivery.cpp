#include "delivery.h"
#include "geometry_cue.h"
#include "cue_bindings.h"
#include <cmath>
#include <limits>
#include <numeric>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/pixdesc.h>
}

namespace freej_edit {
namespace {
bool available(DeliveryPreset preset) {
  const bool webm=preset==DeliveryPreset::webm_sdr;
  return avcodec_find_encoder_by_name(webm ? "libvpx-vp9" : "ffv1") &&
      avcodec_find_encoder_by_name(webm ? "libopus" : "pcm_f32le") &&
      avcodec_find_decoder(webm ? AV_CODEC_ID_VP9 : AV_CODEC_ID_FFV1) &&
      avcodec_find_decoder(webm ? AV_CODEC_ID_OPUS : AV_CODEC_ID_PCM_F32LE) &&
      av_guess_format(webm ? "webm" : "matroska",nullptr,nullptr);
}
std::string text(const Json &value) { return std::get<std::string>(value.value); }
int integer(const Json &value) { return int(std::get<std::int64_t>(value.value)); }
void validate_color(const Json &stream,DeliveryVideo &video,bool first,const std::string &field) {
  const auto &color=stream.at("color");
  auto transfer=av_color_transfer_from_name(text(color.at("transfer")).c_str());
  if (transfer==AVCOL_TRC_SMPTE2084 || transfer==AVCOL_TRC_ARIB_STD_B67)
    throw Error("unavailable_capability",field,"webm-sdr does not support HDR (PQ or HLG)");
  if (transfer==AVCOL_TRC_UNSPECIFIED) transfer=AVCOL_TRC_BT709;
  if (transfer!=AVCOL_TRC_BT709 && transfer!=AVCOL_TRC_SMPTE170M && transfer!=AVCOL_TRC_IEC61966_2_1)
    throw Error("unavailable_capability",field,"webm-sdr requires BT.709, SMPTE 170M or sRGB transfer");
  auto primaries=av_color_primaries_from_name(text(color.at("primaries")).c_str());
  if (primaries==AVCOL_PRI_UNSPECIFIED) primaries=AVCOL_PRI_BT709;
  if (primaries!=AVCOL_PRI_BT709 && primaries!=AVCOL_PRI_SMPTE170M && primaries!=AVCOL_PRI_BT470BG)
    throw Error("unavailable_capability",field,"webm-sdr requires BT.709, SMPTE 170M or BT.470BG primaries");
  const auto *pixels=av_pix_fmt_desc_get(av_get_pix_fmt(text(stream.at("pixel_format")).c_str()));
  if (!pixels || pixels->comp[0].depth>8 || integer(stream.at("width"))>4096 || integer(stream.at("height"))>4096)
    throw Error("unavailable_capability",field,"webm-sdr requires 8-bit SDR source pictures up to 4096x4096");
  const auto matrix=av_color_space_from_name(text(color.at("space")).c_str());
  if (matrix!=AVCOL_SPC_UNSPECIFIED && matrix!=AVCOL_SPC_RGB && matrix!=AVCOL_SPC_BT709 &&
      matrix!=AVCOL_SPC_BT470BG && matrix!=AVCOL_SPC_SMPTE170M && matrix!=AVCOL_SPC_BT2020_NCL)
    throw Error("unavailable_capability",field,"webm-sdr cannot convert this source color matrix");
  if (!first && (primaries!=video.primaries || transfer!=video.transfer))
    throw Error("unavailable_capability",field,"webm-sdr requires one common SDR primaries and transfer pair");
  video.primaries=static_cast<AVColorPrimaries>(primaries);
  video.transfer=static_cast<AVColorTransferCharacteristic>(transfer);
}
}

DeliveryPreset delivery_preset(const std::string &name) {
  if (name.empty() || name=="reference") return DeliveryPreset::reference;
  if (name=="webm-sdr") return DeliveryPreset::webm_sdr;
  throw Error("unavailable_capability","/preset","unsupported delivery preset: "+name);
}
const char *delivery_name(DeliveryPreset preset) {
  return preset==DeliveryPreset::webm_sdr ? "webm-sdr" : "reference";
}
void require_delivery(DeliveryPreset preset) {
  if (!available(preset))
    throw Error("unavailable_capability","/preset",std::string(delivery_name(preset))+
        (preset==DeliveryPreset::webm_sdr ? " requires the WebM muxer, libvpx-vp9 and libopus encoders, and VP9/Opus decoders"
                                          : " requires Matroska, FFV1 and float32 PCM"));
}
Json delivery_capabilities() {
  return Json::Object{
      {"reference",Json::Object{{"available",available(DeliveryPreset::reference)},{"muxer","matroska"},
          {"video_encoder","ffv1"},{"audio_encoder","pcm_f32le"}}},
      {"webm-sdr",Json::Object{{"available",available(DeliveryPreset::webm_sdr)},{"muxer","webm"},
          {"video_encoder","libvpx-vp9"},{"audio_encoder","libopus"}}},
      {"ffmpeg",av_version_info()}};
}
int delivery_channels(const Project &project) {
  if (project.sequence) return project.audio_channels;
  return project.audio_stream>=0 ? integer(project.source.streams[project.audio_stream].at("channels")) : 0;
}
DeliveryVideo validate_delivery(const Project &project,DeliveryPreset preset) {
  require_delivery(preset);
  DeliveryVideo video;
  video.width=project.width; video.height=project.height;
  if (preset==DeliveryPreset::reference) return video;
  if (video.width<2 || video.height<2 || video.width%2 || video.height%2 || video.width>1920 || video.height>1920)
    throw Error("unavailable_capability","/canvas","webm-sdr requires even dimensions between 2 and 1920");
  if (Rational(60)<project.cadence || Rational(1)<Rational(project.cadence.den,project.cadence.num))
    throw Error("unavailable_capability","/cadence","webm-sdr requires a cadence of 1..60 frames per second");
  if (Rational(300)<project.finish-project.begin)
    throw Error("unavailable_capability","/duration","webm-sdr supports up to 300 seconds");
  const auto duration_denominator=(project.finish-project.begin).den;
  const auto factor=duration_denominator/std::gcd(duration_denominator,project.cadence.num);
  if (project.cadence.den>std::numeric_limits<int>::max() || project.cadence.num>std::numeric_limits<int>::max()/factor)
    throw Error("unavailable_capability","/cadence","webm-sdr clock exceeds its supported rational precision");
  const auto last=project.request(project.output_count()-1);
  if (last.end-last.begin<Rational(1,1000))
    throw Error("unavailable_capability","/duration","final picture interval is shorter than the WebM timestamp precision");
  const auto channels=delivery_channels(project);
  if (channels>2 || (channels && project.sample_rate!=48000))
    throw Error("unavailable_capability","/audio","webm-sdr requires 48 kHz mono or stereo when audio is present");
  if (channels && last.end_sample==0)
    throw Error("unavailable_capability","/audio","webm-sdr requires a nonempty audio sample interval");
  if (project.audio_stream>=0 && integer(project.source.streams[project.audio_stream].at("sample_rate"))!=48000)
    throw Error("unavailable_capability","/audio","version 1 webm-sdr extraction requires a 48 kHz source");
  if (!project.sequence) {
    const auto &stream=project.source.streams[project.video_stream];
    if (video.width!=integer(stream.at("width")) || video.height!=integer(stream.at("height")))
      throw Error("unavailable_capability","/canvas","version 1 webm-sdr requires the source raster dimensions before display rotation");
    validate_color(stream,video,true,"/assets/0/path");
    const auto *angle=std::get_if<double>(&stream.at("rotation_degrees").value);
    if (!angle || std::abs(*angle/90-std::round(*angle/90))>1e-6)
      throw Error("unavailable_capability","/canvas","webm-sdr requires a quarter-turn display rotation");
    video.rotation=(int(std::round(*angle))%360+360)%360;
    const auto &aspect=stream.at("sample_aspect");
    const int num=integer(aspect.at("num")),den=integer(aspect.at("den"));
    if (num>0) video.sample_aspect=Rational(num,den);
    if (video.rotation==90 || video.rotation==270) {
      std::swap(video.width,video.height);
      video.sample_aspect=Rational(video.sample_aspect.den,video.sample_aspect.num);
    }
    // The WebM display dimensions are integer pixels and the muxer derives
    // SAR from those dimensions. Reject ratios the raster cannot carry exactly.
    if ((video.sample_aspect*Rational(video.width)).den!=1 ||
        Rational(8192)<video.sample_aspect*Rational(video.width))
      throw Error("unavailable_capability","/canvas","WebM cannot represent this sample aspect ratio on the output raster; use a sequence canvas");
  } else {
    bool first=true;
    for (const auto &clip:project.clips) if (clip.kind=="video") {
      if (clip.source.streams[clip.stream].at("rotation_degrees").null())
        throw Error("unavailable_capability","/clips/"+clip.id,"invalid source display rotation");
      validate_color(clip.source.streams[clip.stream],video,first,"/clips/"+clip.id+"/stream");
      first=false;
    }
  }
  return video;
}
std::string identity_digest(const Json &identity) {
  const auto bytes=identity.dump();
  return digest_bytes(reinterpret_cast<const std::uint8_t *>(bytes.data()),bytes.size());
}
Json legacy_delivery_identity(const Project &project) {
  Json::Object assets;
  Json::Array fonts,effects;
  if (project.sequence) for (const auto &clip:project.clips) assets[clip.asset]=clip.source.digest;
  else assets[project.asset_id]=project.source.digest;
  if (project.sequence) for (const auto &title:project.layout().titles)
    fonts.emplace_back(Json::Object{{"title",title.id},{"sha256",title.digest}});
  for (const auto *binding:picture_effects(project)) {
    const auto &effect=*binding;
    effects.emplace_back(Json::Object{{"effect",effect.id},{"plugin",effect.plugin},
        {"provider",effect.descriptor.at("provider_id")},{"build_sha256",effect.descriptor.at("build_sha256")}});
  }
  Json::Object identity{{"project_sha256",identity_digest(project.document)},{"sources",std::move(assets)},
      {"fonts",std::move(fonts)},{"effects",std::move(effects)}};
  if (!project.geometry_cues.empty()) {
    Json::Object cues;
    for (const auto &binding:project.geometry_cues) cues.emplace(binding.id,binding.cue->digest);
    identity.emplace("geometry_cues",std::move(cues));
  }
  return identity;
}
Json delivery_identity(const Project &project) {
  auto identity=legacy_delivery_identity(project);
  auto &fields=std::get<Json::Object>(identity.value);
  fields["version"]=2;
  fields["view"]=project.picture_view();
  if (project.sequence) {
    Json::Object artwork,subtitles;
    const auto &layout=project.layout();
    if (layout.scene) for (const auto &[name,input]:layout.scene->review_inputs) {
      try {
        const auto digest=input->digest();
        // A symlink can be replaced without changing the opened inode. Bind
        // the consumed snapshot and require the selected pathname to agree.
        if (digest_file(input->original_path())!=digest)
          throw Error("media_error","/layout","selected layout input changed after load; destination preserved");
        artwork[std::filesystem::relative(input->original_path(),project.project_path.parent_path()).generic_string()]=digest;
      } catch (const Error &error) {
        if (error.code=="changed_review_input" || error.code=="unverified_review_input")
          throw Error("media_error","/layout","selected layout input changed after load; destination preserved");
        throw;
      }
    }
    for (const auto &attachment:project.subtitles) subtitles[attachment.id]=attachment.srt.digest;
    fields["artwork"]=std::move(artwork);
    fields["subtitles"]=std::move(subtitles);
    fields["caption_font"]=layout.subtitles ? Json(layout.subtitles->font_digest):Json();
  }
  return identity;
}
void check_delivery_inputs(const Project &project) {
  if (!project.project_path.empty() && identity_digest(read_project_document(project.project_path))!=identity_digest(project.document))
    throw Error("media_error","/project","project document changed during delivery");
  std::map<std::filesystem::path,std::string> checked;
  if (!project.source.path.empty()) {
    if (digest_file(project.source.path)!=project.source.digest)
      throw Error("media_error","/assets/0/path","source changed during delivery");
    checked.emplace(project.source.path,project.source.digest);
  }
  for (const auto &clip:project.clips) {
    auto [asset,first]=checked.emplace(clip.source.path,clip.source.digest);
    if ((first ? digest_file(asset->first) : asset->second)!=clip.source.digest)
      throw Error("media_error","/assets","sequence source changed during delivery");
  }
  check_geometry_cue_inputs(project);
  // Titles use raster data from the digest-verified font snapshot held by
  // the project. Its path may be replaced after the snapshot is loaded.
  for (const auto *effect:picture_effects(project)) if (text(effect->descriptor.at("provider_id"))=="frei0r.directory" &&
      digest_file(text(effect->descriptor.at("registration")))!=text(effect->descriptor.at("build_sha256")))
    throw Error("media_error","/effects","effect changed during delivery");
}
}
