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
constexpr double pi=3.14159265358979323846;
void check(bool value,const std::string& message) {
    ++checks; if(!value) throw std::runtime_error(message);
}
void close(double actual,double expected) {
    check(std::abs(actual-expected)<0.00002,
          "expected "+std::to_string(expected)+", got "+std::to_string(actual));
}
void same(const Pose& a,const Pose& b) {
    for(unsigned i=0;i<3;++i) { close(a.position[i],b.position[i]); close(a.scale[i],b.scale[i]); }
    for(unsigned i=0;i<4;++i) close(a.quaternion[i],b.quaternion[i]);
    for(unsigned i=0;i<16;++i) close(a.world[i],b.world[i]);
    check(a.visible==b.visible && a.effective_visible==b.effective_visible,"visibility changed");
}
Handle part(const Scene& scene,unsigned node) { return {scene.generation(),node}; }
Pose pose(const Scene& scene,unsigned node) { return scene.pose(part(scene,node)).value(); }
void seek(Scene& scene,double time) {
    std::string error; check(scene.seek(time,error),error);
}
void set(Scene& scene,Handle node,const PartControls& controls) {
    std::string error; check(scene.set_controls(node,controls,error),error);
}
void clear(Scene& scene,Handle node) {
    std::string error; check(scene.clear_controls(node,error),error);
}
std::array<double,4> xyz(double x,double y,double z) {
    const double sx=std::sin(x/2),cx=std::cos(x/2),sy=std::sin(y/2),cy=std::cos(y/2),sz=std::sin(z/2),cz=std::cos(z/2);
    return {sx*cy*cz+cx*sy*sz,cx*sy*cz-sx*cy*sz,cx*cy*sz+sx*sy*cz,cx*cy*cz-sx*sy*sz};
}
// Metadata-only variants retain Blender's original geometry, samples and BIN.
Bytes variant(const std::filesystem::path& path,const std::function<void(Json&)>& change) {
    std::ifstream input(path,std::ios::binary);
    check(bool(input),"fixture read failed");
    Bytes bytes{std::istreambuf_iterator<char>(input),{}};
    std::uint32_t size; std::memcpy(&size,bytes.data()+12,4);
    auto doc=Json::parse(bytes.begin()+20,bytes.begin()+20+size);
    Bytes binary{bytes.begin()+28+size,bytes.end()};
    change(doc);
    auto meta=doc.dump(); meta.append((4-meta.size()%4)%4,' ');
    Bytes result(28+meta.size()+binary.size());
    auto put=[&](std::size_t offset,std::uint32_t value){std::memcpy(result.data()+offset,&value,4);};
    put(0,0x46546c67); put(4,2); put(8,result.size()); put(12,meta.size()); put(16,0x4e4f534a);
    std::memcpy(result.data()+20,meta.data(),meta.size());
    put(20+meta.size(),binary.size()); put(24+meta.size(),0x004e4942);
    std::copy(binary.begin(),binary.end(),result.begin()+28+meta.size());
    return result;
}
void siblings(Scene& scene,double time,double right_x) {
    const double cube=time*time*time;
    close(pose(scene,0).position[0],4*cube); close(pose(scene,0).world[12],1+4*cube);
    close(pose(scene,1).position[0],right_x); close(pose(scene,1).world[12],1+right_x);
    close(pose(scene,1).position[1],0); close(pose(scene,1).position[2],-2);
}
} // namespace

int main(int argc,char** argv) {
    try {
        check(argc==2,"fixture directory required");
        const std::filesystem::path dir(argv[1]);
        Scene::Clock::time_point now{};
        auto clock=[&](double seconds) {
            now=Scene::Clock::time_point(std::chrono::duration_cast<Scene::Clock::duration>(std::chrono::duration<double>(seconds)));
        };
        Scene scene([&]{return now;});
        std::string error;
        const auto bytes=variant(dir/"duplicate-names.glb",[](Json& doc) {
            // A child under the second mesh also exercises its transform owner.
            doc["nodes"][1]["children"]=Json::array({3});
            doc["nodes"].push_back({{"name","Marker"},{"translation",{1,2,3}}});
            auto left_only=doc["animations"][0];
            left_only["name"]="LeftOnly";
            left_only["channels"]=Json::array();
            for(const auto& channel:doc["animations"][0]["channels"]) {
                if(channel["target"]["node"]==0) left_only["channels"].push_back(channel);
            }
            doc["animations"].push_back(left_only);
        });
        check(scene.open_bytes(bytes,error),error);
        const auto matches=scene.find_part("Accent");
        check(matches.status==Lookup::Status::ambiguous && matches.candidates.size()==2,"duplicate names must retain IDs");
        const auto left=matches.candidates[0],right=matches.candidates[1],parent=part(scene,2),child=part(scene,3);
        check(left.index==0 && right.index==1,"source indices changed");
        check(scene.select_clip("Animation",error),error);
        seek(scene,.25); siblings(scene,.25,-.03125);
        PartControls accent; accent.position[0]=6;
        set(scene,right,accent); siblings(scene,.25,6);
        close(pose(scene,3).world[12],8); close(pose(scene,3).world[13],2); close(pose(scene,3).world[14],1);
        check(!scene.controls(left)->position[0] && scene.controls(right)->position[0]==6,"controls leaked to same-name sibling");
        scene.play(); clock(.25); scene.update(); siblings(scene,.5,6);
        scene.pause(); clock(10); scene.update(); siblings(scene,.5,6); close(scene.playhead(),.5);
        seek(scene,.75); siblings(scene,.75,6);
        clear(scene,right); siblings(scene,.75,-.84375);
        close(pose(scene,3).world[12],1-.84375+1);
        set(scene,right,accent); seek(scene,.25); siblings(scene,.25,6);
        // The script/host can supply an accent using its existing clock/beat.
        // A control mutation while playing samples that same clock immediately.
        scene.play(); clock(10.25); accent.position[0]=7; set(scene,right,accent);
        siblings(scene,.5,7); close(scene.playhead(),.5); scene.pause();
        for(double time:{.75,.25,.5,.5}) { seek(scene,time); siblings(scene,time,7); }
        check(scene.select_clip("Animation",error),error); siblings(scene,0,7);
        seek(scene,.5); siblings(scene,.5,7);
        check(scene.select_clip("LeftOnly",error),error); seek(scene,.5); siblings(scene,.5,7);
        clear(scene,right); siblings(scene,.5,0);
        set(scene,right,accent);
        check(scene.select_clip("Animation",error),error); seek(scene,.5); siblings(scene,.5,7);
        accent.position[0]=6; accent.scale[0]=2; set(scene,right,accent);
        close(pose(scene,1).scale[0],2); close(pose(scene,1).scale[1],1); close(pose(scene,1).scale[2],1);
        close(pose(scene,3).world[12],9);
        accent.rotation[2]=pi/2; set(scene,right,accent);
        close(pose(scene,1).quaternion[2],std::sqrt(.5)); close(pose(scene,1).quaternion[3],std::sqrt(.5));
        close(pose(scene,3).world[12],5); close(pose(scene,3).world[13],2); close(pose(scene,3).world[14],1);
        siblings(scene,.5,6);
        // Clear just one axis, keeping the scale/rotation and authored motion.
        auto partial=scene.controls(right).value(); partial.position[0].reset(); set(scene,right,partial);
        siblings(scene,.5,-.25); close(pose(scene,3).world[12],-1.25);
        check(scene.controls(right)->scale[0]==2 && scene.controls(right)->rotation[2]==pi/2,"axis clear discarded other channels");
        clear(scene,right); siblings(scene,.5,-.25);
        close(pose(scene,1).scale[0],1); close(pose(scene,1).quaternion[2],0);
        close(pose(scene,3).world[12],1.75); close(pose(scene,3).world[13],2);

        PartControls hidden; hidden.visible=false; set(scene,parent,hidden);
        for(unsigned node:{0,1,2,3}) check(!pose(scene,node).effective_visible,"hidden parent did not hide descendant");
        check(pose(scene,1).visible && pose(scene,3).visible,"ancestor changed child local visibility");
        PartControls shown; shown.visible=true; set(scene,right,shown);
        check(pose(scene,1).visible && !pose(scene,1).effective_visible,"child bypassed invisible parent");
        clear(scene,parent);
        check(pose(scene,0).effective_visible && pose(scene,1).effective_visible && pose(scene,3).effective_visible,"clearing parent did not restore inherited visibility");
        set(scene,right,hidden);
        check(pose(scene,0).effective_visible && !pose(scene,1).effective_visible && !pose(scene,3).effective_visible,"visibility leaked or failed inheritance");
        seek(scene,.75); siblings(scene,.75,-.84375);
        check(!pose(scene,1).visible && !pose(scene,3).effective_visible,"sampling erased visibility override");
        clear(scene,right); check(pose(scene,1).visible && pose(scene,3).effective_visible,"clear did not restore visibility");
        PartControls move_parent; move_parent.position[0]=10; set(scene,parent,move_parent);
        close(pose(scene,0).world[12],10+1.6875); close(pose(scene,1).world[12],10-.84375);
        clear(scene,parent); siblings(scene,.75,-.84375);

        set(scene,right,accent); const auto before=pose(scene,1),before_left=pose(scene,0);
        for(unsigned channel=0;channel<3;++channel) for(unsigned axis=0;axis<3;++axis) {
            for(double bad:{std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),
                            -std::numeric_limits<double>::infinity(),std::numeric_limits<double>::max()}) {
                auto invalid=accent;
                auto& values=channel==0?invalid.position:channel==1?invalid.rotation:invalid.scale;
                values[axis]=bad; invalid.visible=false;
                check(!scene.set_controls(right,invalid,error) && error.find("finite")!=std::string::npos,"invalid override accepted");
                same(pose(scene,1),before); same(pose(scene,0),before_left);
                check(scene.controls(right)->position==accent.position && scene.controls(right)->rotation==accent.rotation &&
                      scene.controls(right)->scale==accent.scale && scene.controls(right)->visible==accent.visible,"invalid transaction partially replaced controls");
            }
        }
        check(!scene.open(dir/"authored-cubic.glb",error),"unsupported open accepted");
        same(pose(scene,1),before); scene.update(); same(pose(scene,1),before);
        check(scene.controls(right)->position[0]==6,"failed open discarded controls");
        check(!scene.set_controls(scene.clips()[0].id,accent,error),"clip handle used as part");
        check(scene.open_bytes(bytes,error),error);
        check(!scene.set_controls(right,accent,error) && !scene.clear_controls(right,error) && !scene.controls(right),"stale handle accepted");
        check(!scene.controls({scene.generation(),999999}),"invalid node controls readable");
        check(!scene.controls(part(scene,1))->position[0],"reopen inherited old controls");
        close(pose(scene,1).position[0],0); check(pose(scene,1).visible,"reopen inherited old visibility");

        const auto rotated=variant(dir/"duplicate-names.glb",[](Json& doc) {
            doc["nodes"][1]["rotation"]=xyz(.2,.3,.4);
            doc["nodes"][1]["scale"]={2,3,4};
        });
        check(scene.open_bytes(rotated,error),error); check(scene.select_clip("Animation",error),error); seek(scene,.5);
        PartControls rotation; rotation.rotation[2]=1; rotation.scale[0]=-2; set(scene,part(scene,1),rotation);
        auto quaternion=xyz(.2,.3,1);
        for(unsigned axis=0;axis<4;++axis) close(pose(scene,1).quaternion[axis],quaternion[axis]);
        close(pose(scene,1).scale[0],-2); close(pose(scene,1).scale[1],3); close(pose(scene,1).scale[2],4);
        close(pose(scene,0).quaternion[2],0);
        for(double time:{.25,.75,.5}) {
            seek(scene,time);
            for(unsigned axis=0;axis<4;++axis) close(pose(scene,1).quaternion[axis],quaternion[axis]);
        }
        rotation.rotation[2].reset(); set(scene,part(scene,1),rotation);
        quaternion=xyz(.2,.3,.4);
        for(unsigned axis=0;axis<4;++axis) close(pose(scene,1).quaternion[axis],quaternion[axis]);
        clear(scene,part(scene,1)); close(pose(scene,1).scale[0],2);
        check(scene.open(dir/"static.glb",error),error);
        PartControls static_control; static_control.position[1]=3; static_control.scale[0]=0; static_control.visible=false;
        set(scene,part(scene,1),static_control); scene.play(); clock(100); scene.update();
        close(pose(scene,1).position[1],3); close(pose(scene,1).scale[0],0); check(!pose(scene,1).visible,"static override lost");
        clear(scene,part(scene,1)); close(pose(scene,1).position[1],0); close(pose(scene,1).scale[0],1);
        check(pose(scene,1).visible,"static visibility did not restore");
        std::cout << checks << " assertions executed, 0 failed, 0 skipped\n";
    } catch(const std::exception& e) {
        std::cerr << "after " << checks << " assertions: " << e.what() << '\n'; return 1;
    }
}
