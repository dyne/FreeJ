#ifndef FREEJ_EDITOR_PROJECT_H
#define FREEJ_EDITOR_PROJECT_H
#include "caption_glossary.h"
#include "media.h"
#include "video_index.h"
#include "review_inputs.h"
#include "../engine/composition_tick.h"
#include <functional>
#include <optional>
class Filter;
class FilterInstance;
namespace freej_edit {
struct AudioTrack {
  std::string id, replace, sidechain;
  double gain=1, threshold=0.1, reduction=0.25;
  std::optional<double> gain_db;
  double input_gain=1;
  bool mute=false, limiter=false;
  Rational delay, attack, release;
};
class BeatControl;
struct AutomationKey { Rational at; Json value; };
struct Automation { Json value; std::string interpolation; std::vector<AutomationKey> keys; std::shared_ptr<const BeatControl> beat; };
struct Effect {
  std::string id,plugin;
  std::string clock="project";
  bool bypass=false;
  std::shared_ptr<Filter> prototype;
  Json descriptor;
  std::map<std::string,Automation> parameters;
};
struct SequenceBox {
  std::string name;
  double x, y, width, height;
};
struct SequenceScene {
  Json boxes;
  std::vector<std::uint32_t> artwork;
  std::vector<std::filesystem::path> inputs;
  ReviewInputs review_inputs;
};
class PreviewVideoIndex;
class PreviewAudioIndex;
struct SequenceClip {
  std::string id, asset, track, kind, fit;
  MediaInfo source;
  int stream=-1, rotation=0, crop_x=0, crop_y=0, crop_width=0, crop_height=0;
  Rational at, begin, end, fade_in, fade_out, aspect{1};
  Rational available_begin, available_end;
  VideoIndex frames;
  AudioIndex audio_index;
  std::shared_ptr<PreviewVideoIndex> preview_video;
  std::shared_ptr<PreviewAudioIndex> preview_audio;
  std::map<std::string,Automation> controls;
  std::vector<Effect> effects;
  bool lanczos=false;
  const std::vector<FrameStamp> &video_frames() const {
    static const std::vector<FrameStamp> empty;
    return frames ? *frames : empty;
  }
  Rational source_time(Rational sequence_time) const { return begin+sequence_time-at; }
  bool active_at(Rational sequence_time) const { return !(sequence_time<at) && sequence_time<at+(end-begin); }
};
struct SequenceMixer {
  Effect effect;
  std::vector<std::size_t> inputs;
  std::string outgoing,incoming,progress,easing;
  double from=0,to=1;
  Rational begin,end;
  std::int64_t first=0,last=0;
  bool deferred_handles=false;
  bool active_at(Rational t) const { return !(t<begin) && t<end; }
};
struct SubtitleCue {
  std::string id, text;
  Rational begin, end;
  Json json() const;
};
inline const Rational srt_time_base{1,1000};
inline constexpr std::size_t srt_cue_limit=4096;
struct SrtFile {
  std::string digest;
  std::vector<SubtitleCue> cues;
};
struct CaptionOverride {
  std::optional<std::string> text;
  bool hidden;
};
struct SubtitleAttachment {
  std::string id, path, asset, source_digest;
  int stream=0;
  SrtFile srt;
  std::map<std::string,CaptionOverride> caption_overrides;
  Json source_json() const;
};
struct OutputFrame {
  std::int64_t index=0, source_index=0, first_sample=0, end_sample=0;
  Rational begin, end, source_time;
};
struct TextBounds {
  int left, top, right, bottom;
};
struct Title {
  std::string id,text,font,digest;
  Rational begin,end;
  int x=0,y=0,width=0,height=0;
  int anchor_x=0,anchor_y=0; // 0=start, 1=center, 2=end along the safe area
  TextBounds ink{}, safe{};
  std::vector<std::uint32_t> pixels;
  Json metadata;
  std::map<std::string,Automation> controls;
};
struct SubtitleStyle {
  SequenceBox box;
  TextBounds safe_area;
  int x, y, width, height;
  std::string role;
  std::string field, font, font_digest;
  std::shared_ptr<const std::vector<std::uint8_t>> font_bytes;
  Json style, metadata;
};
struct VideoPlacement {
  std::optional<SequenceBox> box;
  std::optional<bool> lanczos;
};
struct SequenceLayout {
  std::string id;
  int width=0, height=0;
  std::shared_ptr<const SequenceScene> scene;
  std::map<std::string,VideoPlacement> placements;
  std::vector<Title> titles;
  std::optional<SubtitleStyle> subtitles;
  const VideoPlacement &placement(const SequenceClip &clip) const;
};
struct GeometryCue;
struct GeometryCueBinding {
  std::string id, path;
  Rational at, cadence;
  Rational reveal_duration, reveal_finish;
  std::int64_t first=0, end=0;
  std::vector<std::size_t> layers;
  std::shared_ptr<const GeometryCue> cue;
  std::shared_ptr<const ReviewInput> input;
  std::optional<std::int64_t> frame_at(Rational sequence_time) const;
  std::optional<double> progress_at(Rational sequence_time) const;
};
struct Project {
  bool sequence=false;
  bool watching_inputs=false;
  VideoIndexes video_indexes;
  std::vector<SequenceLayout> layouts;
  std::size_t default_layout=0;
  int audio_channels=0;
  std::vector<SequenceClip> clips;
  std::vector<SubtitleAttachment> subtitles;
  std::vector<GeometryCueBinding> geometry_cues;
  CaptionGlossary caption_glossary;
  std::vector<Effect> effects;
  std::vector<Effect> before_titles,after_titles;
  std::map<std::string,std::vector<Effect>> track_effects;
  std::vector<SequenceMixer> mixers;
  std::vector<AudioTrack> audio_tracks;
  double master_gain=1;
  Json::Array reactions;
  std::map<std::string,std::shared_ptr<const BeatControl>> beat_reactions;
  Json document;
  MediaInfo source;
  std::vector<FrameStamp> frames;
  std::int64_t first=0, end=0;
  int video_stream=-1, audio_stream=-1, sample_rate=48000, width=0, height=0;
  Rational cadence, begin, finish, audio_origin, picture_fade_out;
  Rational picture_gain(Rational at) const;
  std::string asset_id, clip_id;
  std::filesystem::path project_path;
  const SequenceLayout &layout() const { return layouts[default_layout]; }
  std::size_t resolve_layout(const std::optional<std::string> &id) const;
  void select_layout(const std::optional<std::string> &id);
  Json picture_view() const;
  Json report() const;
  std::int64_t output_count() const;
  std::int64_t sample_at(Rational elapsed) const;
  freej_engine::CompositionRequest request(std::int64_t index,std::uint64_t epoch=0) const;
  OutputFrame resolve(std::int64_t index) const;
  Json explain(std::int64_t index) const;
};
enum class ProjectLoadMode { regular, read_only };
// Interactive output negotiation after validating the sequence format, before
// probing/indexing assets. This never replaces complete project validation.
using PrepareAudioOutput=std::function<void(int channels,int sample_rate)>;
Project load_project(const std::filesystem::path &path,ProjectLoadMode mode=ProjectLoadMode::regular,
    MediaVerification verification=MediaVerification::direct,const VideoIndexes *retained_indexes=nullptr,
    const PrepareAudioOutput &prepare_audio={});
Json read_project_document(const std::filesystem::path &path);
Project load_sequence(Json document,const std::filesystem::path &path,ProjectLoadMode mode=ProjectLoadMode::regular,
    MediaVerification verification=MediaVerification::direct,const VideoIndexes *retained_indexes=nullptr,
    const PrepareAudioOutput &prepare_audio={});
void load_titles(Project &project,SequenceLayout &layout,const Json *placements,const std::string &field,
    std::size_t &total_pixels,bool infer_duration);
Json title_report(const SequenceLayout &layout);
Json title_explain(const SequenceLayout &layout,Rational time);
void load_subtitle_style(const Project &project,SequenceLayout &layout,SequenceBox box,const std::string &role,
    const std::string &field);
void validate_subtitle_rasters(const Project &project);
Json subtitle_style_report(const SequenceLayout &layout);
Json subtitle_explain(const Project &project,const SequenceLayout &layout,Rational tick);
SrtFile read_srt(const std::filesystem::path &path,const std::string &field);
Json import_srt(const std::filesystem::path &path);
Json edit_capabilities();
Effect script_effect(const std::string &plugin, const Json &parameters, unsigned arity);
void script_parameters(Effect &effect, const Json &parameters);
void load_effects(Project &project);
std::vector<const Effect *> picture_effects(const Project &project);
Effect load_mixer_effect(const Project &project,const Json &value,const std::string &field);
std::unique_ptr<FilterInstance> effect_instance(const Effect &effect,int width,int height);
void effect_parameters(const Effect &effect,FilterInstance &instance,Rational time);
Json effect_explain(const Project &project,Rational time);
Json scoped_effect_explain(const Project &project,Rational time);
std::map<std::string,Automation> load_clip_controls(const Json &value,const std::string &field);
double clip_control(const SequenceClip &clip,const std::string &name,Rational time,double fallback);
Json sequence_report(const Project &project);
Json sequence_explain(const Project &project,std::int64_t index);
Project movie_project(const std::filesystem::path &path,Rational cadence);
int cli(int argc,char **argv);
int cli(int argc,char **argv,int (*rehearse)(const std::string &));
}
#endif
