#ifndef FREEJ_EDITOR_RENDER_H
#define FREEJ_EDITOR_RENDER_H
#include "delivery.h"
#include <functional>
namespace freej_edit {
using EffectInstances=std::vector<std::unique_ptr<FilterInstance>>;
EffectInstances effect_instances(const std::vector<Effect> &effects,int width,int height);
void process_effects(const std::vector<Effect> &effects,EffectInstances &instances,
    freej_engine::Frame &frame,Rational project_time,Rational local_time,const std::function<void()> &check);
std::shared_ptr<freej_engine::CompositionSource> pre_title_effect_source(const Project &project,
    std::shared_ptr<freej_engine::CompositionSource> source,int width,int height);
std::shared_ptr<freej_engine::CompositionSource> effect_source(const Project &project,std::shared_ptr<freej_engine::CompositionSource> source);
std::shared_ptr<freej_engine::CompositionSource> effect_source(const Project &project,
    std::shared_ptr<freej_engine::CompositionSource> source,int width,int height);
Json export_rgba_frame(const Project &project,const std::filesystem::path &output,Rational time,
                       bool premultiplied);
Json swatch(const Project &project,const std::filesystem::path &output,std::int64_t frame);
std::shared_ptr<freej_engine::CompositionSource> title_source(const Project &project,const SequenceLayout &layout,
    std::shared_ptr<freej_engine::CompositionSource> source,bool transparent=false);
std::shared_ptr<freej_engine::CompositionSource> sequence_source(const Project &project,
    const SequenceLayout &layout,bool delivery_color,bool include_audio=true,bool transparent=false);
std::shared_ptr<freej_engine::CompositionSource> review_picture_source(const Project &project,const SequenceLayout &layout,
    bool transparent=false);
// Project must outlive the context-local source and its settled preparation.
std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project);
std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project,
    std::shared_ptr<const AudioData> audio);
std::shared_ptr<freej_engine::CompositionSource> delivery_source(const Project &project,bool delivery_color);
std::size_t delivery_pixel(const DeliveryVideo &video,int x,int y);
Json render(const Project &project,const std::filesystem::path &output,
            const std::function<bool()> &cancelled={});
Json render_command(const Project &project,const std::filesystem::path &output);
Json render_command(const Project &project,const std::filesystem::path &output,DeliveryPreset preset);
Json render_range(const Project &project,const std::filesystem::path &output,
                  std::int64_t first,std::int64_t end,const std::function<bool()> &cancelled={});
Json preview(const Project &project,const std::filesystem::path &output,const std::string &cut,
             std::int64_t context,const std::function<bool()> &cancelled={});
Json preview_command(const Project &project,const std::filesystem::path &output,const std::string &cut,std::int64_t context);
Json preview_edge(const Project &project,const std::filesystem::path &output,const std::string &cut,
                  std::int64_t context,const std::function<bool()> &cancelled,const std::string &edge);
Json preview_edge_command(const Project &project,const std::filesystem::path &output,const std::string &cut,
                          std::int64_t context,const std::string &edge);
Json patch_project(const std::filesystem::path &project,const std::filesystem::path &patch,bool dry_run);
Json apply_project_patch(const std::filesystem::path &project,const Json &patch,bool dry_run);
}
#endif
