#ifndef FREEJ_EDITOR_MEDIA_H
#define FREEJ_EDITOR_MEDIA_H
#include "json.h"
#include <filesystem>
#include <functional>
#include <memory>

namespace freej_edit {
struct Rational {
  std::int64_t num=0, den=1;
  Rational(std::int64_t n=0, std::int64_t d=1);
  Json json() const { return Json::Object{{"num",num},{"den",den}}; }
};
Rational operator+(Rational a, Rational b);
Rational operator-(Rational a, Rational b);
Rational operator*(Rational a, Rational b);
bool operator<(Rational a, Rational b);
bool operator==(Rational a, Rational b);
std::int64_t ceiling(Rational value);

struct FrameStamp {
  std::int64_t index=0, pts=0, duration=0;
  Rational time_base, begin, end;
  bool key_frame=false;
  std::int64_t seek_pts=0;
  Json json() const;
};
class VideoIndexScan {
public:
  VideoIndexScan(const std::filesystem::path &path,int stream,const std::function<bool()> &cancelled);
  ~VideoIndexScan();
  // Each emitted interval has a known end, including at a checkpoint boundary.
  bool next(FrameStamp &stamp);
  void seek(std::int64_t pts);
private:
  struct State;
  std::unique_ptr<State> state_;
};
struct VideoPicture {
  std::vector<std::uint8_t> rgb;
  Json measurement_metadata;
  int width=0, height=0;
  std::int64_t seek_pts=0, first_decoded_pts=0, decoded_count=0;
};
class PictureReader {
public:
  PictureReader(const std::filesystem::path &path,int stream);
  ~PictureReader();
  VideoPicture read(const std::vector<FrameStamp> &frames,std::int64_t index,
                    const std::function<bool()> &cancelled,bool delivery_color);
private:
  struct State;
  std::unique_ptr<State> state_;
};
struct AudioBlock {
  std::int64_t pts=0, offset=0;
  Rational time_base, begin;
  int sample_rate=0, channels=0;
  std::vector<float> samples; // Interleaved source-rate PCM, after codec priming/discard.
  std::int64_t count() const { return samples.size()/channels; }
};
struct AudioData {
  std::vector<AudioBlock> blocks;
  Rational origin, end;
  bool has_samples=false;
  std::int64_t leading_discard=0, trailing_discard=0;
};
// Sequential decoded PCM. Only the current codec block is retained; summary
// carries the original sample clock and codec discard through EOF.
struct AudioIndex;
class AudioStreamReader {
public:
  AudioStreamReader(const std::filesystem::path &path,int stream,std::int64_t sample_limit=0,
                    const std::function<void()> &checkpoint={});
  AudioStreamReader(const std::filesystem::path &path,int stream,Rational begin,Rational end,
                    std::int64_t sample_limit,AudioIndex *index,const std::function<void()> &checkpoint={});
  ~AudioStreamReader();
  bool next(AudioBlock &block,const std::function<void()> &checkpoint={});
  bool scan_index(std::size_t count,const std::function<void()> &checkpoint);
  bool seek_index(std::int64_t pts,int sample_rate,const std::function<void()> &checkpoint);
  const AudioData &summary() const;
private:
  struct State;
  std::unique_ptr<State> state_;
};
struct AudioSeekPoint {
  std::int64_t pts;
  Rational begin;
  int samples,rate,skip,discard;
};
struct AudioIndex {
  // Original decoder timestamps and the validated, de-rounded sample clock.
  std::vector<AudioSeekPoint> frames;
  int minimum_sample_rate=0;
  bool independent=true;
};
AudioData validate_audio(const std::filesystem::path &path,int stream,Rational begin,Rational end,AudioIndex &index);
class AudioRangeReader {
public:
  AudioRangeReader(const std::filesystem::path &path,int stream,const AudioIndex &index);
  ~AudioRangeReader();
  std::vector<AudioBlock> read(Rational begin,Rational end,const std::function<void()> &checkpoint);
private:
  struct State;
  std::unique_ptr<State> state_;
};
struct MediaInfo {
  std::filesystem::path path;
  std::string digest;
  Json::Array streams;
  int first_video=-1;
  std::shared_ptr<const class ReviewInput> review_input;
  const std::filesystem::path &input_path() const;
};
enum class MediaVerification { direct, watched, preview, progressive };
MediaInfo inspect(const std::filesystem::path &path);
MediaInfo inspect(const std::filesystem::path &path,Json *format_metadata,
    MediaVerification verification=MediaVerification::direct);
std::vector<FrameStamp> scan_video(const std::filesystem::path &path,int stream);
std::vector<FrameStamp> scan_video(const std::filesystem::path &path,int stream,std::size_t limit);
std::vector<FrameStamp> mp4_video_index(const std::filesystem::path &path,int index,
    const std::function<bool()> &cancelled);
VideoPicture read_picture(const std::filesystem::path &path,int stream,
                          const std::vector<FrameStamp> &frames,std::int64_t index,bool linear=false);
VideoPicture read_picture(const std::filesystem::path &path,int stream,
                          const std::vector<FrameStamp> &frames,std::int64_t index,bool linear,
                          const std::function<bool()> &cancelled);
VideoPicture read_picture(const std::filesystem::path &path,int stream,
                          const std::vector<FrameStamp> &frames,std::int64_t index,bool linear,
                          const std::function<bool()> &cancelled,bool delivery_color);
void read_measurement_pictures(const std::filesystem::path &path,int stream,const std::vector<FrameStamp> &frames,
                              const std::function<void(const FrameStamp &,const VideoPicture &)> &consume);
void read_delivery_pictures(const std::filesystem::path &path,int stream,const std::vector<FrameStamp> &frames,
                            bool webm,const std::function<void(const FrameStamp &,const VideoPicture &)> &consume);
void stream_delivery_pictures(const std::filesystem::path &path,int stream,bool webm,std::int64_t limit,
                            const std::function<void(const FrameStamp &,const VideoPicture &)> &consume);
AudioData read_audio(const std::filesystem::path &path,int stream,Rational begin,Rational end);
AudioData read_audio(const std::filesystem::path &path,int stream,Rational begin,Rational end,std::int64_t sample_limit);
std::string digest_file(const std::filesystem::path &path);
std::string digest_bytes(const std::uint8_t *bytes,std::size_t count);
std::string digest_pcm(const float *samples,std::size_t count);
Json probe(const std::filesystem::path &path, int stream=-1,
           std::int64_t first=-1, std::int64_t end=-1);
}
#endif
