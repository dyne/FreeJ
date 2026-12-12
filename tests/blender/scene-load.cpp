#include "blender_scene_runtime.hpp"
#include <threepp/animation/AnimationMixer.hpp>
#include <threepp/objects/Mesh.hpp>
#include <nlohmann/json.hpp>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

using namespace freej::blender;
using Json=nlohmann::json;
using Bytes=std::vector<std::uint8_t>;
namespace {
int checks=0;
void check(bool v,const std::string& message) { ++checks; if(!v) throw std::runtime_error(message); }
void close(double a,double b) { check(std::abs(a-b)<0.00002,"pose/projection mismatch: "+std::to_string(a)+" != "+std::to_string(b)); }
Bytes read(const std::filesystem::path& path) {
    std::ifstream input(path,std::ios::binary);
    check(bool(input),"fixture read failed"); return {std::istreambuf_iterator<char>(input),{}};
}
std::uint32_t word(const Bytes& b,std::size_t offset) { std::uint32_t x; std::memcpy(&x,b.data()+offset,4); return x; }
void put(Bytes& b,std::size_t offset,std::uint32_t x) { std::memcpy(b.data()+offset,&x,4); }
struct Fixture {
    Json doc; Bytes binary;
    explicit Fixture(const Bytes& b) {
        auto n=word(b,12); doc=Json::parse(b.begin()+20,b.begin()+20+n);
        binary={b.begin()+28+n,b.end()};
    }
    Bytes bytes() const {
        auto meta=doc.dump(); meta.append((4-meta.size()%4)%4,' ');
        Bytes result(28+meta.size()+binary.size());
        put(result,0,0x46546c67); put(result,4,2); put(result,8,result.size());
        put(result,12,meta.size()); put(result,16,0x4e4f534a);
        std::memcpy(result.data()+20,meta.data(),meta.size());
        put(result,20+meta.size(),binary.size()); put(result,24+meta.size(),0x004e4942);
        std::copy(binary.begin(),binary.end(),result.begin()+28+meta.size()); return result;
    }
};
Handle part(const Scene& scene,std::uint32_t i) { return {scene.generation(),i}; }
void sample_binding(Scene& scene,bool wrapper=false) {
    auto& runtime=scene.runtime();
    auto left=runtime.model.nodes.at(0),right=runtime.model.nodes.at(1);
    check(left.get()!=right.get() && left->uuid!=right->uuid,"distinct source nodes collapsed");
    check(scene.valid_part(part(scene,0)) && scene.valid_part(part(scene,1)),"source handles missing");
    if(wrapper) check(!dynamic_cast<threepp::Mesh*>(left.get()) && left->children.size()==2,"multi-primitive transform owner missing");
    else check(dynamic_cast<threepp::Mesh*>(left.get()),"collapsed mesh transform owner missing");
    const auto& tracks=runtime.model.animations.at(0)->getTracks();
    check(tracks.size()==2,"two source channels not retained");
    threepp::AnimationMixer mixer(*runtime.model.scene);
    mixer.clipAction(runtime.model.animations.at(0))->play(); mixer.update(.5);
    runtime.model.scene->updateMatrixWorld(true);
    auto lp=scene.pose(part(scene,0)),rp=scene.pose(part(scene,1));
    close(lp->position[0],.5); close(rp->position[0],-.25);
    close(lp->world[12],1.5); close(rp->world[12],.75);
    if(wrapper) for(auto* mesh:left->children) {
        close(mesh->position.x,0); close(mesh->matrixWorld->elements[12],1.5);
    }
}
} // namespace

int main(int argc,char** argv) {
    try {
        check(argc==2,"fixture directory required"); const std::filesystem::path dir(argv[1]);
        Scene scene; std::string error;
        check(scene.generation()==0 && scene.parts().empty(),"initial scene not empty");
        check(!scene.valid_part({0,0}) && !scene.pose({0,0}),"empty scene accepted handle");
        check(!scene.open(dir/"absent.glb",error) && error.find("cannot open")!=std::string::npos,"missing file diagnostic");
        check(scene.open(dir/"fixtures/static.glb",error),error);
        check(scene.parts().size()==3 && scene.clips().empty(),"static inventory");
        check(scene.find_part("AccentLeft").status==Lookup::Status::found,"named lookup");
        check(scene.find_part("no-such-part").status==Lookup::Status::missing,"missing lookup");
        check(scene.parts()[0].id.index==0 && scene.parts()[0].parent==2,"source hierarchy");
        close(scene.pose(part(scene,0))->world[12],1);
        for(auto name:{"triangle.glb","png.glb","jpeg.glb"}) check(scene.open(dir/name,error),error);
        const auto old=part(scene,0);
        for(auto name:{"baked-linear.glb","duplicate-names.glb","empty-names.glb"}) {
            check(scene.open(dir/"fixtures"/name,error),error); sample_binding(scene);
            if(std::string(name)=="duplicate-names.glb") {
                auto result=scene.find_part("Accent");
                check(result.status==Lookup::Status::ambiguous && result.candidates.size()==2 && result.candidates[0].index==0 && result.candidates[1].index==1,"ambiguous names must expose candidate IDs");
            }
            if(std::string(name)=="empty-names.glb") {
                auto result=scene.find_part("");
                check(result.status==Lookup::Status::ambiguous && result.candidates.size()==2,"empty author names lost");
            }
            check(scene.find_clip("Animation").status==Lookup::Status::found,"clip inventory");
        }
        check(!scene.valid_part(old) && !scene.pose(old),"old scene handle accepted");
        Fixture original(read(dir/"fixtures/baked-linear.glb"));
        auto delayed=original;
        std::set<unsigned> time_accessors;
        for(const auto& sampler:delayed.doc["animations"][0]["samplers"])
            time_accessors.insert(sampler["input"].get<unsigned>());
        for(auto index:time_accessors) {
            const auto& a=delayed.doc["accessors"][index];
            const auto& v=delayed.doc["bufferViews"][a["bufferView"].get<unsigned>()];
            auto offset=v.value("byteOffset",0u)+a.value("byteOffset",0u);
            for(unsigned i=0;i<a["count"].get<unsigned>();++i) {
                auto* p=delayed.binary.data()+offset+i*v.value("byteStride",4u);
                float t; std::memcpy(&t,p,4); t+=1; std::memcpy(p,&t,4);
            }
        }
        check(scene.open_bytes(delayed.bytes(),error),error);
        close(scene.clips()[0].duration,2);
        {
            threepp::AnimationMixer mixer(*scene.runtime().model.scene);
            mixer.clipAction(scene.runtime().model.animations[0])->play(); mixer.update(.5);
            close(scene.pose(part(scene,0))->position[0],0);
            mixer.update(1);
            close(scene.pose(part(scene,0))->position[0],.5);
            close(scene.pose(part(scene,1))->position[0],-.25);
        }
        auto wrapper=original;
        wrapper.doc["meshes"][0]["primitives"].push_back(wrapper.doc["meshes"][0]["primitives"][0]);
        check(scene.open_bytes(wrapper.bytes(),error),error); sample_binding(scene,true);
        auto duplicated_clip=original;
        duplicated_clip.doc["animations"].push_back(duplicated_clip.doc["animations"][0]);
        check(scene.open_bytes(duplicated_clip.bytes(),error),error);
        auto clips=scene.find_clip("Animation");
        check(clips.status==Lookup::Status::ambiguous && clips.candidates.size()==2 && clips.candidates[0].index!=clips.candidates[1].index,"clip identity collapsed by name");
        auto sparse=original;
        auto primitive=sparse.doc["meshes"][0]["primitives"][0];
        auto pi=primitive["attributes"]["POSITION"].get<unsigned>();
        auto ia=sparse.doc["accessors"][primitive["indices"].get<unsigned>()];
        auto pa=sparse.doc["accessors"][pi];
        sparse.doc["accessors"][pi].erase("bufferView"); sparse.doc["accessors"][pi].erase("byteOffset");
        sparse.doc["accessors"][pi]["sparse"]={{"count",3},{"indices",{{"bufferView",ia["bufferView"]},{"byteOffset",ia.value("byteOffset",0)},{"componentType",ia["componentType"]}}},{"values",{{"bufferView",pa["bufferView"]},{"byteOffset",pa.value("byteOffset",0)}}}};
        check(scene.open_bytes(sparse.bytes(),error),error);
        auto* sparse_mesh=dynamic_cast<threepp::Mesh*>(scene.runtime().model.nodes.at(0).get());
        close(sparse_mesh->geometry()->getAttribute<float>("position")->getX(1),1.5);
        close(sparse_mesh->geometry()->getAttribute<float>("position")->getY(2),1);
        sample_binding(scene);
        auto multiple=original;
        multiple.doc["scenes"].push_back(multiple.doc["scenes"][0]);
        check(scene.open_bytes(multiple.bytes(),error),error); sample_binding(scene);
        // The same source indices instantiate independent objects in each scene.
        check(scene.runtime().model.nodes.at(0)->parent==scene.runtime().model.nodes.at(2).get(),"selected scene parent lost");
        multiple.doc["nodes"].push_back({{"name","Unselected"}});
        multiple.doc["scenes"][1]["nodes"]=Json::array({3});
        check(scene.open_bytes(multiple.bytes(),error),error);
        check(scene.parts().size()==3 && scene.find_part("Unselected").status==Lookup::Status::missing,"unreachable node exposed");
        sample_binding(scene);
        multiple.doc["scene"]=1;
        check(scene.open_bytes(multiple.bytes(),error),error);
        check(scene.parts().size()==1 && scene.parts()[0].id.index==3 && !scene.valid_part(part(scene,0)),"default scene ignored");
        multiple.doc.erase("scene");
        check(scene.open_bytes(multiple.bytes(),error),error); sample_binding(scene);
        for(auto name:{"perspective-camera.glb","orthographic-camera.glb","punctual-light.glb"}) {
            check(scene.open(dir/"fixtures"/name,error),error);
            auto pose=scene.pose(part(scene,4)); check(bool(pose),"rig source node missing");
            if(std::string(name)=="punctual-light.glb") {
                check(scene.lights().size()==1 && scene.cameras().empty(),"light binding inventory");
                auto l=scene.lights()[0]; check(l.node==part(scene,4) && l.kind==LightDefinition::Kind::directional,"light source identity");
                close(l.intensity,3); close(l.color[1],.5); close(-pose->world[8],-1); close(-pose->world[10],0);
            } else {
                check(scene.cameras().size()==1 && scene.lights().empty(),"camera inventory");
                auto c=scene.cameras()[0]; check(c.node==part(scene,4),"camera source identity");
                if(c.perspective) { close(c.yfov,1.57079632679); close(c.aspect,2); close(c.far,100); close(pose->world[12],7); close(pose->world[13],3); close(pose->world[14],4); }
                else { close(c.xmag,2); close(c.ymag,1); close(c.far,10); close(pose->world[14],4); }
            }
        }
        // All rejection cases operate on a live, altered runtime. Identity,
        // handles, pose and mixer time must survive every failed transaction.
        check(scene.open_bytes(original.bytes(),error),error);
        auto handle=part(scene,0),clip_handle=scene.clips()[0].id;
        check(!scene.valid_part(clip_handle) && !scene.valid_clip(handle),"handle kinds were confused");
        auto* runtime=&scene.runtime();
        const auto active_root=runtime->model.scene;
        threepp::AnimationMixer active(*active_root);
        auto* action=active.clipAction(runtime->model.animations[0]); action->play(); active.update(.25);
        runtime->model.nodes.at(0)->position.x=123; runtime->model.scene->updateMatrixWorld(true);
        const auto before=scene.pose(handle);
        auto reject=[&](const Bytes& bytes,const std::string& why,const ImportLimits& limits=ImportLimits{}) {
            check(!scene.open_bytes(bytes,error,limits),"unexpected acceptance: "+why);
            check(error.find(why)!=std::string::npos,"missing actionable diagnostic "+why+": "+error);
            check(&scene.runtime()==runtime && scene.valid_part(handle) && scene.valid_clip(clip_handle),"failed open replaced runtime/handles");
            close(scene.pose(handle)->position[0],before->position[0]); close(scene.pose(handle)->world[12],before->world[12]); close(action->getTime(),.25);
        };
        reject(read(dir/"fixtures/authored-cubic.glb"),"sampler 0: unsupported CUBICSPLINE");
        auto bad=original.bytes(); bad.resize(bad.size()-1); reject(bad,"declared length");
        reject(Bytes{1,2,3},"truncated");
        bad=original.bytes(); put(bad,12,0xfffffff0); reject(bad,"JSON chunk");
        auto modify=[&](auto fn,const std::string& why) { auto f=original; fn(f.doc); reject(f.bytes(),why); };
        modify([](auto& d){d["buffers"][0]["uri"]="outside.bin";},"URI buffers");
        modify([](auto& d){d["buffers"][0]["uri"]="data:application/octet-stream;base64,AAAA";},"URI buffers");
        modify([](auto& d){d["images"][0]["uri"]="outside.png";},"URI image");
        modify([](auto& d){d["extensionsRequired"]=Json::array({"FUTURE_extension"});},"FUTURE_extension");
        modify([](auto& d){d["extensionsUsed"]=Json::array({"EXT_meshopt_compression"});},"compressed");
        modify([](auto& d){d["bufferViews"][0]["extensions"]["EXT_meshopt_compression"]=Json::object();},"meshopt");
        modify([](auto& d){d["skins"]=Json::array({Json::object()});},"skins");
        modify([](auto& d){d["meshes"][0]["primitives"][0]["targets"]=Json::array();},"morph");
        modify([](auto& d){d["nodes"][0]["children"]=Json::array({2});},"cycle");
        modify([](auto& d){d["nodes"][0]["translation"]=Json::array({1,2});},"width");
        modify([](auto& d){d["nodes"][0]["rotation"]=Json::array({0,0,0,0});},"normalized");
        modify([](auto& d){d["animations"][0]["channels"][0]["target"]["node"]=999999;},"target node");
        modify([](auto& d){d["animations"][0]["channels"][0]["target"]["path"]="weights";},"animation path weights");
        modify([](auto& d){d["accessors"][0]["count"]=1000000000;},"accessor count");
        modify([](auto& d){d["bufferViews"][0]["byteLength"]=1000000000;},"bufferView exceeds");
        modify([](auto& d){d["scene"]=99;},"default scene");
        auto bad_times=original;
        auto times=bad_times.doc["accessors"][bad_times.doc["animations"][0]["samplers"][0]["input"].get<unsigned>()];
        auto offset=bad_times.doc["bufferViews"][times["bufferView"].get<unsigned>()].value("byteOffset",0)+times.value("byteOffset",0);
        std::memcpy(bad_times.binary.data()+offset+4,bad_times.binary.data()+offset,4);
        reject(bad_times.bytes(),"strictly increasing");
        ImportLimits limits; limits.encoded_bytes=10; reject(original.bytes(),"encoded byte limit",limits);
        limits={}; limits.json_bytes=8; reject(original.bytes(),"JSON byte limit",limits);
        limits={}; limits.nodes=2; reject(original.bytes(),"node count limit",limits);
        limits={}; limits.decoded_bytes=100; reject(original.bytes(),"decoded byte limit",limits);
        limits={}; limits.image_dimension=1; reject(original.bytes(),"image dimension limit",limits);
        limits={}; limits.hierarchy_depth=0; reject(original.bytes(),"depth limit",limits);
        auto many_textures=original;
        for(int i=0;i<100;++i) many_textures.doc["textures"].push_back(original.doc["textures"][0]);
        limits={}; limits.decoded_bytes=64*1024; reject(many_textures.bytes(),"decoded byte limit",limits);
        auto many_scenes=original;
        for(int i=0;i<100;++i) many_scenes.doc["scenes"].push_back(original.doc["scenes"][0]);
        limits={}; limits.decoded_bytes=256*1024; reject(many_scenes.bytes(),"decoded byte limit",limits);
        auto image=original;
        auto iv=image.doc["images"][0]["bufferView"].get<unsigned>();
        auto io=image.doc["bufferViews"][iv].value("byteOffset",0);
        image.binary[io+16]=0; image.binary[io+17]=0; image.binary[io+18]=0x20; image.binary[io+19]=1;
        reject(image.bytes(),"image dimension limit");
        // A decode failure that passes the bounded metadata checks is atomic too.
        image=original; image.binary[io+32]^=255; reject(image.bytes(),"loader could not construct scene");
        Scene other; check(other.open_bytes(original.bytes(),error),error);
        check(!other.valid_part(handle),"handle from another Scene accepted");
        const auto previous=scene.generation();
        check(scene.open_bytes(original.bytes(),error),error);
        check(scene.generation()!=previous && !scene.valid_part(handle) && !scene.valid_clip(clip_handle),"successful reopen failed to fence stale IDs");
        std::cout << checks << " assertions executed, 0 failed, 0 skipped\n";
    } catch(const std::exception& e) { std::cerr << "after " << checks << " assertions: " << e.what() << '\n'; return 1; }
}
