#include "blender_scene.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace freej::blender;
using Json=nlohmann::json;
using Bytes=std::vector<std::uint8_t>;
namespace {
int checks=0;
void check(bool value,const std::string& message) {
    ++checks;
    if(!value) throw std::runtime_error(message);
}
void close(double actual,double expected) {
    check(std::abs(actual-expected)<0.00002,
          "expected "+std::to_string(expected)+", got "+std::to_string(actual));
}
void same(const Pose& a,const Pose& b) {
    for(unsigned i=0;i<3;++i) { close(a.position[i],b.position[i]); close(a.scale[i],b.scale[i]); }
    for(unsigned i=0;i<4;++i) close(a.quaternion[i],b.quaternion[i]);
    for(unsigned i=0;i<16;++i) close(a.world[i],b.world[i]);
}
Pose pose(const Scene& scene,unsigned node=0) { return scene.pose({scene.generation(),node}).value(); }
struct FakeClock {
    Scene::Clock::time_point time{};
    void at(double seconds) {
        time=Scene::Clock::time_point(std::chrono::duration_cast<Scene::Clock::duration>(std::chrono::duration<double>(seconds)));
    }
};
std::uint32_t word(const Bytes& b,std::size_t offset) {
    std::uint32_t result; std::memcpy(&result,b.data()+offset,4); return result;
}
void put(Bytes& b,std::size_t offset,std::uint32_t value) { std::memcpy(b.data()+offset,&value,4); }
struct Fixture {
    Json doc; Bytes binary;
    explicit Fixture(const std::filesystem::path& path) {
        std::ifstream input(path,std::ios::binary);
        check(bool(input),"fixture read failed");
        Bytes bytes{std::istreambuf_iterator<char>(input),{}};
        const auto size=word(bytes,12);
        doc=Json::parse(bytes.begin()+20,bytes.begin()+20+size);
        binary={bytes.begin()+28+size,bytes.end()};
    }
    Bytes bytes() const {
        auto meta=doc.dump(); meta.append((4-meta.size()%4)%4,' ');
        Bytes result(28+meta.size()+binary.size());
        put(result,0,0x46546c67); put(result,4,2); put(result,8,result.size());
        put(result,12,meta.size()); put(result,16,0x4e4f534a);
        std::memcpy(result.data()+20,meta.data(),meta.size());
        put(result,20+meta.size(),binary.size()); put(result,24+meta.size(),0x004e4942);
        std::copy(binary.begin(),binary.end(),result.begin()+28+meta.size());
        return result;
    }
    unsigned accessor(const std::vector<float>& values,unsigned width) {
        const auto offset=binary.size();
        binary.resize(offset+values.size()*4);
        std::memcpy(binary.data()+offset,values.data(),values.size()*4);
        const auto view=doc["bufferViews"].size();
        doc["bufferViews"].push_back({{"buffer",0},{"byteOffset",offset},{"byteLength",values.size()*4}});
        const auto index=doc["accessors"].size();
        doc["accessors"].push_back({{"bufferView",view},{"componentType",5126},
            {"count",values.size()/width},{"type",width==1?"SCALAR":width==3?"VEC3":"VEC4"}});
        doc["buffers"][0]["byteLength"]=binary.size();
        return index;
    }
    void channel(Json& clip,unsigned node,const std::string& path,const std::string& mode,
                 const std::vector<float>& times,const std::vector<float>& values) {
        const auto input=accessor(times,1),output=accessor(values,path=="rotation"?4:3);
        const auto index=clip["samplers"].size();
        clip["samplers"].push_back({{"input",input},{"output",output},{"interpolation",mode}});
        clip["channels"].push_back({{"sampler",index},{"target",{{"node",node},{"path",path}}}});
    }
};
void select(Scene& scene,const std::string& name) {
    std::string error; check(scene.select_clip(name,error),error);
}
void seek(Scene& scene,double time) {
    std::string error; check(scene.seek(time,error),error);
}
} // namespace

int main(int argc,char** argv) {
    try {
        check(argc==2,"fixture directory required");
        const std::filesystem::path dir(argv[1]);
        FakeClock clock;
        Scene scene([&]{return clock.time;});
        std::string error;
        check(scene.open(dir/"baked-linear.glb",error),error);
        select(scene,"Animation");
        check(!scene.playing(),"selection must pause"); close(scene.playhead(),0);
        std::ifstream evaluated(dir/"blender-evaluated.json");
        const auto expected=Json::parse(evaluated);
        for(const auto& sample:expected["poses"]) {
            seek(scene,sample["seconds"]);
            for(unsigned node=0;node<2;++node) {
                const auto p=pose(scene,node);
                close(p.position[0],sample["local_x"][node]);
                close(p.world[12],sample["world_x"][node]);
            }
        }
        seek(scene,.5); check(std::abs(pose(scene).position[0]-2)>1,"baked ease collapsed to endpoint lerp");
        const auto middle=pose(scene);
        for(double time:{.75,.1,1.0,0.0,.5,.5}) seek(scene,time);
        same(pose(scene),middle);
        // The source-index transform can be an importer-created mesh wrapper.
        Fixture wrapper(dir/"baked-linear.glb");
        wrapper.doc["meshes"][0]["primitives"].push_back(wrapper.doc["meshes"][0]["primitives"][0]);
        Scene wrapped([&]{return clock.time;});
        check(wrapped.open_bytes(wrapper.bytes(),error),error);
        select(wrapped,"Animation"); seek(wrapped,.5); same(pose(wrapped),middle);
        seek(scene,0); scene.play();
        for(double time:{.013,.09,.2,.3,.49,.5}) { clock.at(time); scene.update(); }
        same(pose(scene),middle); close(scene.playhead(),.5);
        scene.pause();
        // A second independent scene gets only a single update at the same time.
        Scene sparse([&]{return clock.time;});
        check(sparse.open(dir/"baked-linear.glb",error),error);
        select(sparse,"Animation"); clock.at(10); sparse.play();
        clock.at(10.5); sparse.update(); same(pose(sparse),middle);
        scene.pause(); const auto frozen=pose(scene); const auto paused=scene.playhead();
        clock.at(100); scene.update(); same(pose(scene),frozen); close(scene.playhead(),paused);
        scene.play(); scene.play(); clock.at(100.125); scene.update();
        close(scene.playhead(),paused+.125);
        scene.pause(); seek(scene,.5); same(pose(scene),middle);
        scene.play(); seek(scene,.25); clock.at(100.375); scene.update();
        close(scene.playhead(),.5); same(pose(scene),middle);
        scene.pause(); seek(scene,1); close(pose(scene).position[0],4);
        seek(scene,9); close(scene.playhead(),1); close(pose(scene).position[0],4);
        scene.set_loop(true);
        for(double time:{1.0,2.0}) { seek(scene,time); close(scene.playhead(),0); close(pose(scene).position[0],0); }
        seek(scene,.5); scene.play(); clock.at(101.875); scene.update();
        close(scene.playhead(),0); close(pose(scene).position[0],0);
        scene.pause(); scene.set_loop(false);

        // Add tiny analytical channels to the original Blender mesh bytes.
        // LINEAR rotation follows shortest-arc spherical interpolation. The
        // second quaternion's sign deliberately opposes the first's hemisphere.
        Fixture fixture(dir/"static.glb");
        const std::vector<float> times{0,1,2};
        const std::vector<float> translation{2,0,0, 4,0,0, 8,0,0};
        const std::vector<float> scale{1,2,3, 3,4,5, 5,6,7};
        const std::vector<float> rotation{0,0,0,1, 0,0,-std::sqrt(3.f)/2,-.5f, 0,0,0,1};
        auto make_clip=[&](const std::string& name,const std::string& mode,const std::vector<float>& key_times) {
            Json clip={{"name",name},{"samplers",Json::array()},{"channels",Json::array()}};
            fixture.channel(clip,0,"translation",mode,key_times,translation);
            fixture.channel(clip,0,"scale",mode,key_times,scale);
            fixture.channel(clip,0,"rotation",mode,key_times,rotation);
            return clip;
        };
        auto linear=make_clip("Linear","LINEAR",times);
        auto step=make_clip("Step","STEP",times);
        auto delayed=make_clip("Delayed","LINEAR",{1,2,3});
        Json other={{"name","Other"},{"samplers",Json::array()},{"channels",Json::array()}};
        fixture.channel(other,1,"translation","LINEAR",times,{0,0,-2, -2,0,-2, -4,0,-2});
        Json zero={{"name","Zero"},{"samplers",Json::array()},{"channels",Json::array()}};
        fixture.channel(zero,0,"translation","LINEAR",{0},{7,8,9});
        fixture.doc["animations"]=Json::array({linear,step,delayed,other,zero});
        check(scene.open_bytes(fixture.bytes(),error),error);
        select(scene,"Linear"); seek(scene,.25);
        close(pose(scene).position[0],2.5);
        for(unsigned axis=0;axis<3;++axis) close(pose(scene).scale[axis],1.5+axis);
        close(pose(scene).quaternion[2],std::sin(3.141592653589793/12));
        close(pose(scene).quaternion[3],std::cos(3.141592653589793/12));
        close(pose(scene).world[12],3.5);
        const auto linear_pose=pose(scene);
        for(int repeat=0;repeat<3;++repeat) {
            select(scene,"Step");
            for(double time:{0.0,.5,1.0-1e-6}) {
                seek(scene,time); close(pose(scene).position[0],2); close(pose(scene).scale[0],1);
                close(pose(scene).quaternion[2],0); close(pose(scene).quaternion[3],1);
            }
            seek(scene,1); close(pose(scene).position[0],4); close(pose(scene).scale[0],3);
            close(std::abs(pose(scene).quaternion[2]),std::sqrt(3.)/2);
            close(std::abs(pose(scene).quaternion[3]),.5);
            seek(scene,2); close(pose(scene).position[0],8); close(pose(scene).scale[0],5);
            close(pose(scene).quaternion[2],0); close(pose(scene).quaternion[3],1);
            seek(scene,.5); close(pose(scene).position[0],2);
            select(scene,"Other"); seek(scene,.5);
            close(pose(scene).position[0],0); close(pose(scene).scale[0],1); close(pose(scene).quaternion[2],0);
            close(pose(scene,1).position[0],-1); close(pose(scene,1).world[12],0);
            select(scene,"Linear"); seek(scene,.25); same(pose(scene),linear_pose);
            close(pose(scene,1).position[0],0); close(pose(scene,1).position[2],-2);
        }
        select(scene,"Delayed"); close(scene.clips()[2].duration,3);
        for(double time:{0.0,.5,1.0}) { seek(scene,time); close(pose(scene).position[0],2); }
        seek(scene,1.5); close(pose(scene).position[0],3); close(pose(scene).scale[0],2);
        close(pose(scene).quaternion[2],.5); close(pose(scene).quaternion[3],std::sqrt(3.)/2);
        seek(scene,3); close(pose(scene).position[0],8);
        scene.set_loop(true); seek(scene,3); close(scene.playhead(),0); close(pose(scene).position[0],2);
        select(scene,"Zero"); close(scene.clips()[4].duration,0);
        for(bool loop:{false,true}) {
            scene.set_loop(loop); seek(scene,999); scene.play(); clock.at(500); scene.update();
            close(scene.playhead(),0); close(pose(scene).position[0],7); close(pose(scene).position[1],8);
            check(std::isfinite(pose(scene).position[2]),"zero duration produced nonfinite pose"); scene.pause();
        }
        select(scene,"Linear"); seek(scene,.25); scene.play();
        const auto before=pose(scene); const auto handle=scene.clips()[0].id;
        for(double bad:{-1.0,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}) {
            check(!scene.seek(bad,error) && error.find("finite and nonnegative")!=std::string::npos,"invalid seek accepted");
            same(pose(scene),before); close(scene.playhead(),.25); check(scene.playing(),"invalid seek paused playback");
        }
        check(!scene.open(dir/"authored-cubic.glb",error),"unsupported open accepted");
        same(pose(scene),before); close(scene.playhead(),.25); check(scene.playing(),"failed open changed transport");
        auto duplicate=fixture;
        duplicate.doc["animations"].push_back(linear);
        check(scene.open_bytes(duplicate.bytes(),error),error);
        check(!scene.select_clip(handle,error),"stale clip accepted");
        check(!scene.select_clip("Linear",error) && error.find("ambiguous")!=std::string::npos,"ambiguous clip accepted");
        const auto candidates=scene.find_clip("Linear").candidates;
        check(candidates.size()==2 && scene.select_clip(candidates[1],error),error);
        seek(scene,.25); same(pose(scene),linear_pose);
        check(!scene.select_clip("absent",error),"missing clip accepted"); same(pose(scene),linear_pose);
        check(scene.open(dir/"static.glb",error),error);
        const auto rest=pose(scene); scene.play(); clock.at(1000); scene.update(); same(pose(scene),rest);
        seek(scene,20); scene.set_loop(true); scene.update(); close(scene.playhead(),0); same(pose(scene),rest);
        std::cout << checks << " assertions executed, 0 failed, 0 skipped\n";
    } catch(const std::exception& e) {
        std::cerr << "after " << checks << " assertions: " << e.what() << '\n'; return 1;
    }
}
