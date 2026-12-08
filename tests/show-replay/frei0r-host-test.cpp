#include <context.h>
#include <generator_layer.h>
#include <frei0r_freej.h>
#include <algorithm>
#include <fstream>
#include <unistd.h>
#ifdef FREEJ_FREI0R_BUNDLED
#include <frei0r/bundle.h>
extern "C" const f0r_plugin_descriptor_t freej_fixture_descriptor;
extern "C" int freej_fixture_kind;
extern "C" int freej_fixture_temporal;
#endif
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <atomic>

struct PluggerTestAccess {
#ifdef FREEJ_FREI0R_BUNDLED
  static bool bind(Context &env, const f0r_plugin_descriptor_t *descriptor) {
    return env.plugger.register_builtin(&env, descriptor);
  }
#endif
  static void add(Plugger &plugger, const char *dir) { plugger.addsearchdir(dir); }
};

namespace {
void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}

struct Input : Layer {
  void *feed() override { return nullptr; }
};

// The public FilterInstance entry point takes float. Check the exact value
// that the host promotes to the frei0r callback's double.
constexpr float fractional_time = 0.123456789f;

void expect_timestamp(const uint32_t *frame, double expected) {
  double timestamp;
  std::memcpy(&timestamp, frame + 2, sizeof(timestamp));
  require(std::memcmp(&timestamp, &expected, sizeof(timestamp)) == 0,
          "timestamp changed before the effect callback");
}

void parameters(FilterInstance &instance, GeneratorLayer *layer = nullptr) {
  require(instance.parameters.len() == 5, "parameter count");
  auto *prototype = static_cast<Freior *>(instance.proto);
  const char *names[] = {"toggle", "amount", "color", "position", "text"};
  for (int i = 0; i < 5; ++i) {
    require(std::string(prototype->param_infos[i].name) == names[i] &&
            std::string(prototype->get_parameter_description(i)) == names[i],
            "plugin construction changed retained parameter metadata");
  }
  auto *toggle = instance.parameters.pick(1);
  require(instance.get_parameter(1) && *static_cast<bool *>(toggle->get()), "ABI boolean threshold");
  require(instance.get_parameter(2) && *static_cast<double *>(instance.parameters.pick(2)->get())==0 &&
          instance.get_parameter(3) && static_cast<double *>(instance.parameters.pick(3)->get())[2]==0 &&
          instance.get_parameter(4) && static_cast<double *>(instance.parameters.pick(4)->get())[1]==0 &&
          instance.get_parameter(5) && std::string(static_cast<char *>(instance.parameters.pick(5)->get()))=="default text", "verified typed defaults");
  char *provider_text=const_cast<char *>("provider replacement");
  prototype->f0r_set_param_value(instance.core,&provider_text,4);
  require(std::string(static_cast<char *>(instance.parameters.pick(5)->get()))=="default text" &&
          instance.get_parameter(5) && std::string(static_cast<char *>(instance.parameters.pick(5)->get()))==provider_text,
          "getter retained provider-owned string storage");
  for (int step = 0; step < 64; ++step) {
    bool enabled = step % 2;
    double n = step / 64.0;
    double color[] = {n, 0.25, 0.875};
    double point[] = {0.5, n};
    void *values[] = {&enabled, &n, color, point};
    const size_t sizes[] = {sizeof(enabled), sizeof(n), sizeof(color), sizeof(point)};
    for (int idx = 1; idx <= 4; ++idx) {
      auto *param = instance.parameters.pick(idx);
      if (layer) {
        require(param->set(values[idx-1]) && layer->set_parameter(idx), "layer setter");
        std::memset(param->value, 0xff, sizes[idx-1]);
        require(param->layer_get_f != nullptr, "layer getter registration");
        param->layer_get_f(layer, param, idx);
      } else {
        require(instance.set_parameter_value(idx, values[idx-1]), "filter setter");
        std::memset(param->value, 0xff, sizes[idx-1]);
        require(instance.get_parameter(idx), "filter getter");
      }
      require(std::memcmp(param->get(), values[idx-1], sizes[idx-1]) == 0, "round trip");
    }
  }
  for(const std::string text:{std::string("replacement"),std::string("Grüße €"),std::string(8192,'x'),std::string()}) {
    auto owned=text;
    require(instance.set_parameter_value(5,Parameter::STRING,owned.c_str()), "owned string setter");
    std::fill(owned.begin(),owned.end(),'!');
    require(instance.get_parameter(5) && std::string(static_cast<char *>(instance.parameters.pick(5)->get()))==text,
            "string replacement, empty value or borrowed caller storage");
  }
  double invalid=std::numeric_limits<double>::quiet_NaN(),out_of_range=1.1;
  double invalid_color[]={0,0,invalid},invalid_point[]={0,2};
  require(!instance.set_parameter_value(1,Parameter::NUMBER,&out_of_range) &&
          !instance.set_parameter_value(2,Parameter::NUMBER,&invalid) &&
          !instance.set_parameter_value(3,Parameter::COLOR,invalid_color) &&
          !instance.set_parameter_value(4,Parameter::POSITION,invalid_point), "checked native parameter types/domains");
  auto *text=instance.parameters.pick(5);
  const std::string too_large(1024*1024+1,'x');
  require(!instance.set_parameter_value(5,Parameter::STRING,too_large.c_str()), "string limit unchecked");
  auto setter=text->filter_set_f;auto getter=text->filter_get_f;
  text->filter_set_f=nullptr;text->filter_get_f=nullptr;
  require(!instance.set_parameter_value(5,Parameter::STRING,"missing") && !instance.get_parameter(5), "missing parameter callbacks");
  text->filter_set_f=setter;text->filter_get_f=getter;
  require(!instance.get_parameter(0) && !instance.set_parameter(6), "one-based index bounds");
  if (layer) require(text->set(const_cast<char *>("source string")) && layer->set_parameter(5), "generator string ABI");
}

void temporal_replay(const std::shared_ptr<Filter> &prototype) {
  std::unique_ptr<FilterInstance> linear(prototype->new_instance()),seek(prototype->new_instance());
  require(linear && seek,"temporal instances");
  double early=0.25;
  require(!seek->set_parameter_value(2,Parameter::NUMBER,&early) && !seek->get_parameter(2) &&
          seek->set_parameter_value(2,&early), "legacy pending/checked constructed controls");
  require(linear->prepare_frame(16,8) && seek->prepare_frame(16,8) && seek->get_parameter(2) &&
          *static_cast<double *>(seek->parameters.pick(2)->get())==early, "pending control lost at first construction");
  require(linear->get_parameter(5) && std::string(static_cast<char *>(linear->parameters.pick(5)->get()))=="default text", "verified string default");
  std::array<uint32_t,128> input;input.fill(0x71123456);
  const Frei0rFrame frame{input.data(),16,8};
  auto tick=[&](FilterInstance &inst,int n) {
    double amount=n/8.0;
    const char *text=n<2 ? "a":"longer";
    require(inst.set_parameter_value(2,Parameter::NUMBER,&amount) &&
            inst.set_parameter_value(5,Parameter::STRING,text), "temporal controls");
    auto *output=inst.process_frames_at(n/25.0,&frame,1);
    require(output,"temporal dispatch");return output[0];
  };
  std::array<uint32_t,5> expected;
  for(int n=0;n<5;++n) expected[n]=tick(*linear,n);
  require(tick(*seek,4)!=expected[4], "temporal fixture has no history dependence");
  for(int target:{3,1,4,0}) {
    require(seek->reset_frame(), "explicit temporal reset");
    for(int n=0;n<=target;++n) require(tick(*seek,n)==expected[n], "reset/replay differs from linear play");
  }
  double selected=0.625;const std::string owned(4096,'z');
  bool enabled=false;double color[]={0.125,0.25,0.875},point[]={0.25,0.75};
  require(seek->set_parameter_value(2,Parameter::NUMBER,&selected) &&
          seek->set_parameter_value(5,Parameter::STRING,owned.c_str()) &&
          seek->set_parameter_value(1,Parameter::BOOL,&enabled) &&
          seek->set_parameter_value(3,Parameter::COLOR,color) &&
          seek->set_parameter_value(4,Parameter::POSITION,point), "selected controls before resize");
  auto selected_controls=[&] {
    for(int i=1;i<=5;++i) if(!seek->get_parameter(i)) return false;
    return *static_cast<bool *>(seek->parameters.pick(1)->get())==enabled &&
      *static_cast<double *>(seek->parameters.pick(2)->get())==selected &&
      !std::memcmp(seek->parameters.pick(3)->get(),color,sizeof(color)) &&
      !std::memcmp(seek->parameters.pick(4)->get(),point,sizeof(point)) &&
      std::string(static_cast<char *>(seek->parameters.pick(5)->get()))==owned;
  };
  require(seek->prepare_frame(32,16) && selected_controls(), "resize lost selected controls");
  require(seek->reset_frame() && selected_controls(), "reset lost selected controls");
  require(linear->get_parameter(5) && std::string(static_cast<char *>(linear->parameters.pick(5)->get()))=="longer", "cross-instance string ownership");
}

void fixture_mixer(const std::shared_ptr<Filter> &prototype) {
  auto *native = static_cast<Freior *>(prototype.get());
  const auto count = native->input_count();
  require(count == 2 || count == 3, "mixer arity");
  Input layer;
  require(layer.init(16, 8, 32) && !prototype->apply(&layer), "mixer admitted as unary filter");
  std::unique_ptr<FilterInstance> first(prototype->new_instance()), second(prototype->new_instance());
  require(first && second && first->prepare_frame(16,8) && second->prepare_frame(16,8), "mixer instances");
  // Deliberately offset all caller rasters from the ABI's alignment boundary.
  alignas(16) std::array<uint32_t,129> a,b,c;
  a.fill(0x71123456); b.fill(0xa9789abc); c.fill(0xe2def012);
  const auto saved_a=a,saved_b=b,saved_c=c;
  Frei0rFrame frames[] = {{a.data()+1,16,8},{b.data()+1,16,8},{c.data()+1,16,8}};
  FilterInstance unprepared(prototype.get());
  require(!unprepared.process_frames_at(0,frames,count), "unconstructed mixer dispatched");
  require(!first->process_frames_at(0,frames,count-1) &&
          !first->process_frames_at(0,frames,count+1) &&
          !first->process_frames_at(0,nullptr,count), "wrong mixer arity dispatched");
  frames[0].width=8;
  require(!first->process_frames_at(0,frames,count), "wrong mixer geometry dispatched");
  frames[0].width=16;
  frames[1].pixels=nullptr;
  require(!first->process_frames_at(0,frames,count), "null mixer input dispatched");
  frames[1].pixels=b.data()+1;
  require(!first->process_frames_at(std::numeric_limits<double>::quiet_NaN(),frames,count), "invalid time dispatched");
  constexpr double seconds=0.123456789012345;
  auto *output=first->process_frames_at(seconds,frames,count);
  const bool rgba=native->info.color_model==F0R_COLOR_MODEL_RGBA8888;
  const uint32_t expected=rgba ? (count==3 ? 0x71129a12 : 0x71129abc) :
                                 (count==3 ? 0x71de9a56 : 0x71789a56);
  require(output && output!=frames[0].pixels && output[0]==expected && output[125]==expected,
          "ordered RGBA mixer channels and straight alpha");
  double actual;
  std::memcpy(&actual,output+126,sizeof(actual));
  // The fixture writes timestamp bytes in ABI RGBA order. Undo canonical conversion.
  auto *bytes=reinterpret_cast<unsigned char *>(&actual);
  if(rgba) { std::swap(bytes[0],bytes[2]); std::swap(bytes[4],bytes[6]); }
  require(actual==seconds, "mixer seconds precision");
  require(a==saved_a && b==saved_b && c==saved_c, "mixer mutated borrowed input");
  std::swap(frames[0],frames[1]);
  auto *other=second->process_frames_at(1.25,frames,count);
  require(other && other!=output && other[0]!=(output[0]), "swapped mixer inputs or instance output isolation");
  bool first_ok=true,second_ok=true;
  auto concurrent=[&](FilterInstance &instance,bool &ok) {
    for(unsigned i=0;i<8;++i) ok=bool(instance.process_frames_at(i/8.0,frames,count)) && ok;
  };
  std::thread one(concurrent,std::ref(*first),std::ref(first_ok));
  std::thread two(concurrent,std::ref(*second),std::ref(second_ok));
  one.join(); two.join();
  require(first_ok && second_ok && a==saved_a && b==saved_b && c==saved_c, "concurrent mixer instances");
  require(!first->prepare_frame(7,8) && first->process_frames_at(seconds,frames,count), "invalid resize destroyed instance");
  require(first->prepare_frame(8,16), "mixer resize");
  require(!first->process_frames_at(seconds,frames,count), "old geometry dispatched after resize");
  for(auto &frame:frames) { frame.width=8; frame.height=16; }
  require(first->process_frames_at(seconds,frames,count), "resized mixer dispatch");
}

void real_effects(Context &context, Input &input) {
  GeneratorLayer source;
  source.init(16, 8, 32);
  source.register_generators(&context.generators);
  require(source.open("onecol0r"), "real onecol0r discovery");
  double c[] = {1.0, 0.5, 0.25};
  require(source.parameters->pick(1)->set(c) && source.set_parameter(1), "onecol0r color");
  auto *generated = static_cast<uint8_t *>(source.feed());
  const uint8_t expected[] = {63, 127, 255, 255};
  require(std::memcmp(generated + 4 * 127, expected, 4) == 0, "real source BGRA sentinel");
  auto *invert = context.filters.search("Invert0r");
  require(invert != nullptr, "real Invert0r discovery");
  std::unique_ptr<FilterInstance> filter(invert->apply(&input));
  require(filter != nullptr, "Invert0r construct");
  generated[3] = 91;
  auto *out = static_cast<uint8_t *>(input.do_filters(generated));
  const uint8_t inverted[] = {192, 128, 0, 91};
  require(std::memcmp(out, inverted, 4) == 0, "Invert0r RGB and preserved alpha");
}

// Emit the same three full frames at each cue for artifact comparison across profiles.
void write_frames(const char *path) {
  Context env;
  Input input;
  require(input.init(16, 8, 32), "parity input");
  real_effects(env, input);
  GeneratorLayer source;
  source.register_generators(&env.generators);
  require(source.init(16, 8, 32) && source.open("onecol0r"), "onecol0r by show name");
  auto *inv = env.filters.search("Invert0r");
  auto *br = env.filters.search("Brightness");
  require(inv && br, "filter show names");
  std::unique_ptr<FilterInstance> invert(inv->apply(&input)), bright(br->apply(&input));
  require(invert && bright, "parity filter construct");
  auto *color_param = source.parameters->pick(1);
  auto *brightness_param = bright->parameters.pick(1);
  require(source.parameters->len() == 1 && color_param &&
          std::string(color_param->name) == "Color" && color_param->type == Parameter::COLOR,
          "onecol0r Color parameter metadata");
  require(invert->parameters.len() == 0 && bright->parameters.len() == 1 && brightness_param &&
          std::string(brightness_param->name) == "Brightness" && brightness_param->type == Parameter::NUMBER,
          "filter parameter metadata");
  require(!env.filters.search("absent-plugin") && !source.open("absent-plugin"), "unknown show name");
  std::ofstream out(path, std::ios::binary);
  out.exceptions(std::ios::badbit | std::ios::failbit);
  for (int tick = 0; tick < 8; ++tick) {
    double time = tick * 0.125;
    double color[] = {tick / 8.0, 1.0 - tick / 8.0, 0.25};
    double amount = tick / 8.0;
    require(color_param->set(color) && source.set_parameter(1) &&
            bright->set_parameter_value(1, &amount), "parity automation");
    require(source.generator->get_parameter(1) && bright->get_parameter(1) &&
            std::memcmp(color_param->get(), color, sizeof(color)) == 0 &&
            *static_cast<double *>(brightness_param->get()) == amount, "parity parameter readback");
    auto *generated = source.generator->process(time, nullptr);
    auto *inverted = invert->process(time, generated);
    auto *adjusted = bright->process(time, inverted);
    for (auto *frame : {generated, inverted, adjusted})
      out.write(reinterpret_cast<const char *>(frame), 16 * 8 * 4);
  }
  out.close();
  std::puts("onecol0r Invert0r Brightness: 8 timestamped cues, 24 full frames");
}

#ifdef FREEJ_FREI0R_BUNDLED
void bundled_controls() {
  Context env;
  const auto entries=env.plugger.catalog();
  auto prototype=[&](const char *id) {
    auto found=std::find_if(entries.begin(),entries.end(),[&](const auto &row){return row.first==id;});
    require(found!=entries.end(),"shipping control fixture missing");return found->second;
  };
  auto color=prototype("colortap");
  std::unique_ptr<FilterInstance> host(color->new_instance()),other(color->new_instance());
  require(host && other && host->prepare_frame(16,16) && other->prepare_frame(16,16),"real string instances");
  std::string selected="sepia";
  require(host->set_parameter_value(1,Parameter::STRING,selected.c_str()),"real string setter");
  selected="overwritten caller";
  require(host->get_parameter(1) && std::string(static_cast<char *>(host->parameters.pick(1)->get()))=="sepia" &&
          other->get_parameter(1) && std::string(static_cast<char *>(other->parameters.pick(1)->get()))=="esses", "real string ownership/defaults");
  auto descriptor=f0r_bundle_plugin_by_id("colortap");
  auto direct=descriptor->construct(16,16);
  require(direct,"direct string instance");
  char *text=const_cast<char *>("sepia");descriptor->set_param_value(direct,&text,0);
  alignas(16) std::array<uint32_t,256> input,abi,expected;
  input.fill(0x71123456);abi=input;
  auto swap=[](uint32_t p){return (p&0xff00ff00u)|((p&255)<<16)|((p>>16)&255);};
  const bool rgba=static_cast<Freior *>(color.get())->info.color_model==F0R_COLOR_MODEL_RGBA8888;
  if(rgba) for(auto &pixel:abi) pixel=swap(pixel);
  descriptor->update(direct,0.25,abi.data(),expected.data());
  if(rgba) for(auto &pixel:expected) pixel=swap(pixel);
  const Frei0rFrame frame{input.data(),16,16};
  auto pixels=host->process_frames_at(0.25,&frame,1);
  require(pixels && std::equal(expected.begin(),expected.end(),pixels),"real string descriptor parity");
  descriptor->destruct(direct);
  require(host->prepare_frame(32,16) && host->get_parameter(1) &&
          std::string(static_cast<char *>(host->parameters.pick(1)->get()))=="sepia" &&
          host->reset_frame() && host->get_parameter(1) &&
          std::string(static_cast<char *>(host->parameters.pick(1)->get()))=="sepia", "real string lost on resize/reset");
  auto delay=prototype("delay0r");
  std::unique_ptr<FilterInstance> linear(delay->new_instance()),seek(delay->new_instance());
  require(linear && seek && linear->prepare_frame(16,16) && seek->prepare_frame(16,16),"real temporal instances");
  double amount=0.075;
  require(linear->set_parameter_value(1,Parameter::NUMBER,&amount) && seek->set_parameter_value(1,Parameter::NUMBER,&amount), "real delay control");
  auto tick=[&](FilterInstance &inst,int n) {
    input.fill(0x71000000u+unsigned(n)*0x00112345u);
    auto *out=inst.process_frames_at(n/25.0,&frame,1);require(out,"real temporal dispatch");return out[0];
  };
  std::array<uint32_t,5> frames;
  for(int n=0;n<5;++n) frames[n]=tick(*linear,n);
  require(tick(*seek,4)!=frames[4],"real delay fixture did not depend on history");
  for(int target:{3,1,4,0}) {
    require(seek->reset_frame() && seek->get_parameter(1) &&
            *static_cast<double *>(seek->parameters.pick(1)->get())==amount,"real delay reset lost control");
    for(int n=0;n<=target;++n) require(tick(*seek,n)==frames[n],"real delay reset/replay differs from linear play");
  }
  // frei0r.hpp replaces its global parameter table in each constructor. Keep
  // an existing instance's controls active while other instances are created.
  std::atomic<bool> go{false},ok{true};
  std::thread constructing([&] {
    while(!go.load()) std::this_thread::yield();
    for(unsigned n=0;n<3000 && ok.load();++n) {
      std::unique_ptr<FilterInstance> current(delay->new_instance());
      if(!current || !current->prepare_frame(16,16)) ok=false;
    }
  });
  std::thread controlling([&] {
    while(!go.load()) std::this_thread::yield();
    for(unsigned n=0;n<50000 && ok.load();++n) {
      double value=(n%8)/8.0;
      if(!linear->set_parameter_value(1,Parameter::NUMBER,&value) || !linear->get_parameter(1) ||
          *static_cast<double *>(linear->parameters.pick(1)->get())!=value) ok=false;
    }
  });
  go=true;constructing.join();controlling.join();
  require(ok,"real C++ plugin construction/control concurrency");
  std::puts("colortap: owned string/defaults, resize/reset and exact descriptor frame parity; delay0r: 4 seeks match linear replay from origin");
  std::puts("delay0r: 3000 constructions overlap 50000 existing-instance control round trips; both threads settled");
}

void bundled_mixers() {
  Context env;
  const auto mixers=env.plugger.mixers();
  for (const char *id : {"sleid0r_wipe-left","RGB"}) {
    const auto *descriptor=f0r_bundle_plugin_by_id(id);
    require(descriptor, "shipping mixer descriptor missing");
    auto found=std::find_if(mixers.begin(),mixers.end(),[&](const auto &row){return row.first==id;});
    require(found!=mixers.end(), "shipping mixer registration missing");
    auto *prototype=static_cast<Freior *>(found->second.get());
    const auto count=prototype->input_count();
    require(count==2 || count==3, "shipping mixer kind");
    std::unique_ptr<FilterInstance> host(prototype->new_instance());
    require(host && host->prepare_frame(32,16), "shipping mixer instance");
    auto direct=descriptor->construct(32,16);
    require(direct, "direct shipping mixer instance");
    alignas(16) std::array<uint32_t,512> a,b,c,expected;
    a.fill(0x71123456); b.fill(0xa9789abc); c.fill(0xe2def012);
    const auto saved_a=a,saved_b=b,saved_c=c;
    auto swap=[](uint32_t p){return (p&0xff00ff00u)|((p&255)<<16)|((p>>16)&255);};
    const bool rgba=prototype->info.color_model==F0R_COLOR_MODEL_RGBA8888;
    for (double position : {0.0,0.25,0.5,1.0}) {
      if(count==2) {
        require(host->set_parameter_value(1,&position), "wipe control");
        descriptor->set_param_value(direct,&position,0);
      }
      for (bool reverse : {false,true}) {
        alignas(16) std::array<uint32_t,512> x=reverse ? b:a, y=reverse ? a:b, z=c;
        if(rgba) for(auto *frame:{&x,&y,&z}) for(auto &pixel:*frame) pixel=swap(pixel);
        descriptor->update2(direct,0.123456789012345,x.data(),y.data(),count==3 ? z.data():nullptr,expected.data());
        if(rgba) for(auto &pixel:expected) pixel=swap(pixel);
        Frei0rFrame frames[]={{reverse ? b.data():a.data(),32,16},
                             {reverse ? a.data():b.data(),32,16},{c.data(),32,16}};
        auto *output=host->process_frames_at(0.123456789012345,frames,count);
        require(output && std::equal(expected.begin(),expected.end(),output), "host differs from direct shipping descriptor");
        if(count==2 && position==0.5) {
          require(output[0]==(reverse ? saved_b[0]:saved_a[0]) &&
                  output[31]==(reverse ? saved_a[31]:saved_b[31]), "wipe spatial direction or alpha");
        }
        if(count==3 && !reverse) require(output[0]==0xff349aa0, "RGB mixer channel order");
      }
    }
    require(a==saved_a && b==saved_b && c==saved_c, "shipping mixer mutated input");
    descriptor->destruct(direct);
    std::printf("%s: 8 exact full-frame descriptor comparisons, channels, alpha and ordered inputs\n",id);
  }
}

void check_builtin() {
  char trace[] = "frei0r-static-trace-XXXXXX";
  int fd = mkstemp(trace);
  require(fd >= 0, "static test trace");
  close(fd);
  setenv("FREEJ_EFFECT_TRACE", trace, 1);
  const auto &fixture = freej_fixture_descriptor;
  require(!f0r_bundle_plugin_by_id("absent-plugin") && !f0r_bundle_plugin_by_index(f0r_bundle_plugin_count()),
          "out-of-range registry lookup");
  {
    Context env;
    const auto filters = env.filters.len(), sources = env.generators.len();
    require(filters > 0 && sources > 0 &&
            env.plugger.refresh(&env) == 0 && env.filters.len() == filters && env.generators.len() == sources,
            "shipping registry inventory or idempotence");
    auto bind = [&](const f0r_plugin_descriptor_t *d) { return PluggerTestAccess::bind(env, d); };
    auto bad = fixture;
    require(!bind(nullptr), "null descriptor");
    bad.descriptor_size--;
    require(!bind(&bad), "short descriptor");
    bad = fixture; ++bad.descriptor_version;
    require(!bind(&bad), "unknown descriptor version");
    bad = fixture; bad.id = nullptr;
    require(!bind(&bad), "missing ID");
    bad = fixture; bad.id = "";
    require(!bind(&bad), "empty ID");
    bad = fixture; bad.get_param_value = nullptr;
    require(!bind(&bad), "missing callback");
    bad = fixture; bad.init = []() { return 0; };
    require(!bind(&bad), "failed init");
    bad = fixture; bad.update = nullptr;
    require(!bind(&bad), "missing single-input update");
    bad = fixture; bad.update2 = nullptr;
    freej_fixture_kind = F0R_PLUGIN_TYPE_MIXER3;
    require(!bind(&bad), "missing mixer update2");
    require(bind(&fixture) && !env.filters.search("Embedded clock") && !env.generators.search("Embedded clock"), "mixer routed");
    auto mixers=env.plugger.mixers();
    auto found=std::find_if(mixers.begin(),mixers.end(),[](const auto &row){return row.first=="test-clock";});
    require(found!=mixers.end(), "separate mixer registration");
    fixture_mixer(found->second);
  }
  freej_fixture_kind = F0R_PLUGIN_TYPE_FILTER;
  {
    std::unique_ptr<Context> env(new Context);
    require(PluggerTestAccess::bind(*env, &fixture) && !PluggerTestAccess::bind(*env, &fixture),
            "register once by canonical ID");
    auto duplicate = fixture;
    duplicate.init = []() -> int { std::abort(); };
    require(!PluggerTestAccess::bind(*env, &duplicate), "duplicate descriptor initialized");
    {
      Context mirror;
      require(PluggerTestAccess::bind(mirror, &fixture), "second context registered static effect");
    }
    Filter *f = env->filters.search("Embedded clock");
    require(f && !env->filters.search("test-clock"), "separate stable ID and display name");
    Input layer;
    layer.init(88, 8, 32);
    require(!f->apply(&layer), "failed static construct");
    layer.init(16, 8, 32);
    std::unique_ptr<FilterInstance> a(f->apply(&layer)), b(f->apply(&layer));
    require(a && b, "two static instances");
    parameters(*a);
    alignas(16) std::array<uint32_t, 128> pixels{};
    layer.fps.set(37);
    expect_timestamp(static_cast<uint32_t *>(layer.do_filters(pixels.data())), 37.0);
    env.reset();
    a.reset();
    require(b->get_parameter(1), "static provider released early");
    expect_timestamp(b->process(fractional_time, pixels.data()), fractional_time);
  }
  {
    freej_fixture_kind = F0R_PLUGIN_TYPE_SOURCE;
    Context env;
    require(PluggerTestAccess::bind(env, &fixture), "static source registration");
    GeneratorLayer source;
    source.init(16, 8, 32);
    source.register_generators(&env.generators);
    require(source.open("Embedded clock"), "embedded source");
    parameters(*source.generator, &source);
    source.fps.set(37);
    auto *generated = static_cast<uint32_t *>(source.feed());
    expect_timestamp(generated, 0.0);
    require(generated[127] == 0xef563412, "static source frame");
    source.close();
    require(!source.parameters && source.open("Embedded clock"), "static source parameter alias");
  }
  {
    freej_fixture_kind=F0R_PLUGIN_TYPE_FILTER;
    freej_fixture_temporal=1;
    Context env;
    require(PluggerTestAccess::bind(env,&fixture), "static temporal registration");
    for(auto &row:env.plugger.catalog()) if(row.first=="test-clock") temporal_replay(row.second);
  }
  freej_fixture_temporal=0;
  std::ifstream events(trace);
  std::string row;
  unsigned init = 0, deinit = 0, construct = 0, destruct = 0, dispatch = 0;
  while (std::getline(events, row)) {
    init += row == "bound init"; deinit += row == "bound deinit";
    construct += row == "bound construct"; destruct += row == "bound destruct";
    dispatch += row == "bound update2";
  }
  require(init == 6 && deinit == init && construct == 15 && destruct == construct, "static lifecycle counts");
  require(dispatch == 20, "invalid mixer invocation reached callback");
  unlink(trace);
  std::puts("embedded descriptors: typed defaults/strings, reset/replay, resize controls, 15 balanced constructions and 20 mixer dispatches");
}
#else
void check(bool real) {
  std::unique_ptr<Context> context(new Context);
  Input input;
  require(input.init(16, 8, 32), "input initialization");
  input.fps.set(37);
  auto &plugger = context->plugger;
  PluggerTestAccess::add(plugger, "other");
  require(plugger.refresh(context.get()) == 0, "two-directory refresh");
  auto *prototype = context->filters.search("Clock filter");
  require(prototype && std::string(prototype->description()) == "filter", "user-directory name precedence");
  require(!context->filters.search("Clock mixer") && !context->generators.search("Clock mixer"), "mixer routed");
  unsigned mixers=0;
  std::unique_ptr<FilterInstance> retired_mixer;
  for (auto &row:context->plugger.mixers()) if (std::string(row.second->name)=="Clock mixer") {
    fixture_mixer(row.second); ++mixers;
    if(static_cast<Freior *>(row.second.get())->input_count()==3) {
      retired_mixer.reset(row.second->new_instance());
      require(retired_mixer && retired_mixer->prepare_frame(16,8), "retained mixer instance");
    }
  }
  require(mixers==4, "all mixer kinds and pixel models retained");
  unsigned temporal=0;
  for(auto &row:context->plugger.catalog()) if(std::string(row.second->name)=="Temporal fixture") {
    temporal_replay(row.second);++temporal;
  }
  require(temporal==1,"directory temporal fixture missing");
  require(!context->generators.search("Packed source"), "undefined source byte order admitted");
  require(!context->filters.search("Failed") && !context->filters.search("Missing"), "invalid plugin admitted");
  auto *native = static_cast<Freior *>(prototype);
  require(native->param_infos.size() == 5 && native->f0r_construct &&
          native->f0r_set_param_value && native->f0r_get_param_value, "native facade callbacks");
  if (real) real_effects(*context, input);
  Input rejected;
  rejected.init(88, 8, 32);
  require(!prototype->apply(&rejected), "failed filter construction");
  std::unique_ptr<FilterInstance> first(prototype->apply(&input));
  require(first != nullptr, "first filter instance");
  parameters(*first);
  alignas(16) std::array<uint32_t, 129> pixels;
  // Supply 4-byte aligned input beginning four bytes after a 16-byte boundary.
  // All bytes including the last pixel and its alpha must survive processing.
  for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = 0xa4911230 + i;
  auto *out = static_cast<uint32_t *>(input.do_filters(pixels.data() + 1));
  expect_timestamp(out, 37.0);
  require(out[0] == 3700 && std::equal(out+4, out+128, pixels.begin()+5), "filter time/alignment/pixels");
  const Frei0rFrame canonical_frame{pixels.data()+1,16,8};
  const auto saved_pixels=pixels;
  auto *canonical=first->process_frames_at(0.123456789012345,&canonical_frame,1);
  require(canonical && canonical[1]==(pixels[2]^0x00ff0000u) && pixels==saved_pixels,
          "canonical unary RGBA conversion or input ownership");
  require(!first->process_frames_at(0,&canonical_frame,2), "filter admitted mixer arity");
  std::unique_ptr<FilterInstance> second(prototype->apply(&input));
  require(second != nullptr, "second filter instance");
  GeneratorLayer source;
  source.register_generators(&context->generators);
  source.init(16, 8, 32);
  require(source.open("Clock source"), "source discovery");
  const Frei0rFrame wrong_source{pixels.data()+1,16,8};
  require(!source.generator->process_frames_at(0,&wrong_source,1), "source admitted on frame-effect API");
  parameters(*source.generator, &source);
  source.fps.set(37);
  auto *generated = static_cast<uint32_t *>(source.feed());
  require(generated && generated[0] == 0 && generated[127] == 0xef563412, "source clock or sentinel");
  expect_timestamp(generated, 0.0);
  // Historical FreeJ passes the BGRA source's physical byte lanes to the RGBA filter.
  const uint8_t *source_lanes = reinterpret_cast<uint8_t *>(generated + 1);
  const uint8_t *filtered_lanes = reinterpret_cast<uint8_t *>(first->process(37, generated) + 1);
  require(filtered_lanes[0] == (source_lanes[0] ^ 0xff) &&
          std::equal(source_lanes+1, source_lanes+4, filtered_lanes+1), "historic byte lane mapping");
  expect_timestamp(first->process(fractional_time, generated), fractional_time);
  source.close();
  require(!source.parameters && !source.set_parameter(1), "closed parameter alias");
  source.init(88, 8, 32);
  require(!source.open("Clock source") && !source.parameters, "failed reopen retained alias");
  source.init(16, 8, 32);
  require(source.open("Clock source") && source.parameters == &source.generator->parameters, "source reopen");
  require(std::rename("home/.freej/plugins/filter.so", "parked") == 0, "remove module");
  require(plugger.refresh(context.get()) == 0, "refresh after removal");
  auto *alternative = context->filters.search("Clock filter");
  require(alternative && std::string(alternative->description()) == "alternative", "second-directory precedence");
  require(std::rename("parked", "home/.freej/plugins/filter.so") == 0, "restore module");
  require(plugger.refresh(context.get()) == 0 &&
          std::string(context->filters.search("Clock filter")->description()) == "filter", "reload original name");
  context.reset();
  const Frei0rFrame retained_frames[]={{pixels.data()+1,16,8},{pixels.data()+1,16,8},{pixels.data()+1,16,8}};
  require(retired_mixer->process_frames_at(2.5,retained_frames,3), "mixer retired across refresh/context teardown");
  retired_mixer.reset();
  require(first->get_parameter(1) && second->get_parameter(1), "prototype retired before live filters");
  source.close();
  first.reset();
  require(second->get_parameter(1), "provider ended with another filter alive");
  second.reset();
}
#endif
}

int main(int argc, char **argv) {
  try {
#ifdef FREEJ_FREI0R_BUNDLED
    if(argc==2 && std::string(argv[1])=="--bundled-mixers") { bundled_mixers(); return 0; }
    if(argc==2 && std::string(argv[1])=="--bundled-controls") { bundled_controls(); return 0; }
#endif
    if (argc == 2 && std::string(argv[1]) == "--backend-sentinel") {
      Context env;
#ifdef FREEJ_FREI0R_BUNDLED
      require(!env.filters.search("Backend sentinel"), "bundle scanned a user module");
#else
      require(env.filters.search("Backend sentinel"), "directory did not discover user module");
#endif
      std::printf("backend sentinel: %s\n", FREEJ_FREI0R_BACKEND);
      return 0;
    }
    if (argc == 3 && std::string(argv[1]) == "--frames") {
      write_frames(argv[2]);
      return 0;
    }
#ifdef FREEJ_FREI0R_BUNDLED
    check_builtin();
#else
    check(argc == 2);
    std::puts("verified directory effects, 512 parameter round trips, clocks, reload and provider lifetime");
#endif
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
  }
}
