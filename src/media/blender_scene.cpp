#include "blender_scene_runtime.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cctype>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace freej::blender {
namespace {
using Json = nlohmann::json;
using Bytes = std::vector<std::uint8_t>;
[[noreturn]] void fail(const std::string& s) { throw std::runtime_error("Blender GLB: " + s); }
void require(bool ok, const std::string& s) { if (!ok) fail(s); }
std::size_t natural(const Json& j) {
    require(j.is_number_integer() && (!j.is_number_unsigned() ? j.get<std::int64_t>() >= 0 : true), "expected a nonnegative integer");
    auto n=j.get<std::uint64_t>();
    require(n <= std::numeric_limits<std::size_t>::max(), "integer out of range");
    return static_cast<std::size_t>(n);
}
std::size_t field(const Json& j, const char* key, std::size_t fallback=0) {
    return j.contains(key) ? natural(j.at(key)) : fallback;
}
std::size_t index(const Json& j, std::size_t count, const std::string& label) {
    auto n=natural(j); require(n<count,label+" index out of range"); return n;
}
const Json& list(const Json& doc, const char* key) {
    static const Json empty=Json::array();
    if (!doc.contains(key)) return empty;
    const auto& a=doc.at(key); require(a.is_array(),std::string(key)+" must be an array"); return a;
}
double number(const Json& j) {
    require(j.is_number(),"expected a number"); auto n=j.get<double>();
    require(std::isfinite(n),"nonfinite value"); return n;
}
void vector(const Json& j, std::size_t n) {
    require(j.is_array() && j.size()==n,"invalid transform/vector width");
    for (const auto& v:j) number(v);
}
std::uint32_t le32(const std::uint8_t* b) {
    return std::uint32_t(b[0]) | std::uint32_t(b[1])<<8 | std::uint32_t(b[2])<<16 | std::uint32_t(b[3])<<24;
}
std::uint32_t be32(const std::uint8_t* b) {
    return std::uint32_t(b[0])<<24 | std::uint32_t(b[1])<<16 | std::uint32_t(b[2])<<8 | std::uint32_t(b[3]);
}
struct Accessor {
    std::size_t offset{}, count{}, width{}, bytes{}, stride{};
    std::size_t sparse_count{}, sparse_indices{}, sparse_values{}, sparse_index_bytes{};
    bool has_base{};
    unsigned component{};
};
struct Preflight {
    Json doc;
    std::size_t bin_offset{}, bin_size{}, budget{};
    const Bytes& bytes;
    const ImportLimits& limits;
    std::vector<Accessor> accessors;
    std::vector<std::size_t> image_costs;
    std::vector<std::size_t> reachable;
    std::map<std::size_t,std::size_t> parents;

    void charge(std::size_t count, std::size_t width) {
        require(width == 0 || count <= (limits.decoded_bytes-budget)/width,"decoded byte limit exceeded");
        budget += count*width;
    }
    const Json& view(std::size_t i) const {
        const auto& views=list(doc,"bufferViews"); require(i<views.size(),"bufferView index out of range"); return views[i];
    }
    std::size_t range(std::size_t vi, std::size_t offset, std::size_t length) const {
        const auto& v=view(vi); auto size=field(v,"byteLength");
        require(offset<=size && length<=size-offset,"accessor/image exceeds bufferView");
        return bin_offset+field(v,"byteOffset")+offset;
    }
    double component(const std::uint8_t* p, unsigned type) const {
        switch(type) {
        case 5120: return static_cast<std::int8_t>(*p);
        case 5121: return *p;
        case 5122: return static_cast<std::int16_t>(std::uint16_t(p[0])|std::uint16_t(p[1])<<8);
        case 5123: return std::uint16_t(p[0])|std::uint16_t(p[1])<<8;
        case 5125: return le32(p);
        case 5126: { auto bits=le32(p); float v; std::memcpy(&v,&bits,4); return v; }
        default: fail("unsupported accessor component");
        }
    }
    double value(const Accessor& a, std::size_t row, std::size_t column) const {
        auto index_at=[&](std::size_t i) {
            const auto* p=bytes.data()+a.sparse_indices+i*a.sparse_index_bytes;
            return a.sparse_index_bytes==1?std::size_t(*p):a.sparse_index_bytes==2?std::size_t(p[0]|unsigned(p[1])<<8):std::size_t(le32(p));
        };
        std::size_t lo=0, hi=a.sparse_count;
        while(lo<hi) { auto mid=lo+(hi-lo)/2; if(index_at(mid)<row) lo=mid+1; else hi=mid; }
        if(lo<a.sparse_count && index_at(lo)==row)
            return component(bytes.data()+a.sparse_values+(lo*a.width+column)*a.bytes,a.component);
        return a.has_base?component(bytes.data()+a.offset+row*a.stride+column*a.bytes,a.component):0;
    }
    const Accessor& acc(const Json& j) const { return accessors.at(index(j,accessors.size(),"accessor")); }

    Preflight(const Bytes& b, const ImportLimits& l): bytes(b), limits(l) {
        require(bytes.size()<=limits.encoded_bytes,"encoded byte limit exceeded");
        require(bytes.size()>=28,"truncated GLB header/chunks");
        require(le32(bytes.data())==0x46546c67 && le32(bytes.data()+4)==2,"expected GLB 2.0");
        require(le32(bytes.data()+8)==bytes.size(),"GLB declared length does not match bytes (truncated or trailing data)");
        const auto json_size=le32(bytes.data()+12);
        require(le32(bytes.data()+16)==0x4e4f534a && json_size%4==0 && json_size<=limits.json_bytes,"invalid JSON chunk or JSON byte limit exceeded");
        require(json_size<=bytes.size()-28,"truncated JSON/BIN chunks");
        bin_offset=28+json_size;
        bin_size=le32(bytes.data()+20+json_size);
        require(le32(bytes.data()+24+json_size)==0x004e4942 && bin_size%4==0 && bin_size==bytes.size()-bin_offset,"invalid BIN chunk length");
        doc=Json::parse(bytes.begin()+20,bytes.begin()+20+json_size);
        require(doc.is_object() && doc.at("asset").at("version")=="2.0","expected glTF asset version 2.0");
        validate();
    }
    void validate() {
        const std::set<std::string> supported{"KHR_lights_punctual","KHR_materials_unlit"};
        for (const auto& ext:list(doc,"extensionsRequired")) {
            auto name=ext.get<std::string>(); require(supported.count(name),"unsupported required extension "+name);
        }
        for (const auto& ext:list(doc,"extensionsUsed")) {
            auto name=ext.get<std::string>();
            require(name!="EXT_meshopt_compression" && name!="KHR_draco_mesh_compression" && name!="EXT_mesh_gpu_instancing",
                    "unsupported compressed/instanced geometry extension "+name);
        }
        require(list(doc,"skins").empty(),"skins are unsupported");
        const auto& buffers=list(doc,"buffers");
        require(buffers.size()==1 && !buffers[0].contains("uri"),"external/data URI buffers unsupported; embed one BIN buffer in GLB");
        auto length=field(buffers[0],"byteLength");
        require(length<=bin_size && bin_size-length<=3,"buffer byteLength does not match BIN chunk");
        for (const auto& v:list(doc,"bufferViews")) {
            require(field(v,"buffer")==0,"bufferView must use embedded buffer zero");
            auto offset=field(v,"byteOffset"), size=field(v,"byteLength");
            require(offset<=length && size<=length-offset,"bufferView exceeds embedded BIN buffer");
            if (v.contains("byteStride")) require(field(v,"byteStride")>=4 && field(v,"byteStride")<=252 && field(v,"byteStride")%4==0,"invalid byteStride");
            require(!v.value("extensions",Json::object()).contains("EXT_meshopt_compression"),"meshopt compressed bufferView unsupported");
        }
        for (const auto& a:list(doc,"accessors")) {
            Accessor x; x.count=field(a,"count"); x.component=field(a,"componentType");
            auto type=a.at("type").get<std::string>();
            x.width=type=="SCALAR"?1:type=="VEC2"?2:type=="VEC3"?3:type=="VEC4"?4:0;
            require(x.width && x.count,"invalid accessor type/count");
            x.bytes=x.component==5120 || x.component==5121?1:x.component==5122 || x.component==5123?2:x.component==5125 || x.component==5126?4:0;
            require(x.bytes,"unsupported accessor componentType");
            if(a.contains("bufferView")) {
                auto vi=index(a.at("bufferView"),list(doc,"bufferViews").size(),"bufferView");
                x.stride=field(view(vi),"byteStride",x.width*x.bytes);
                require(x.stride>=x.width*x.bytes && field(a,"byteOffset")%x.bytes==0,"invalid accessor alignment/stride");
                auto available=field(view(vi),"byteLength");
                require(x.count-1<=available/x.stride,"accessor count exceeds bufferView");
                x.offset=range(vi,field(a,"byteOffset"),(x.count-1)*x.stride+x.width*x.bytes);
                require((x.offset-bin_offset)%x.bytes==0,"misaligned accessor buffer offset"); x.has_base=true;
            } else require(field(a,"byteOffset")==0,"accessor without bufferView has byteOffset");
            charge(x.count,x.width*16); // decoded floats, attributes and loader working copies
            if(a.contains("sparse")) {
                const auto& s=a["sparse"]; x.sparse_count=field(s,"count");
                require(x.sparse_count && x.sparse_count<=x.count,"invalid sparse accessor count");
                const auto& indices=s.at("indices"); const auto& values=s.at("values");
                auto type=field(indices,"componentType");
                x.sparse_index_bytes=type==5121?1:type==5123?2:type==5125?4:0;
                require(x.sparse_index_bytes,"invalid sparse index type");
                auto iv=index(indices.at("bufferView"),list(doc,"bufferViews").size(),"sparse indices");
                auto vv=index(values.at("bufferView"),list(doc,"bufferViews").size(),"sparse values");
                require(!view(iv).contains("byteStride") && !view(vv).contains("byteStride"),"sparse bufferView cannot have stride");
                x.sparse_indices=range(iv,field(indices,"byteOffset"),x.sparse_count*x.sparse_index_bytes);
                x.sparse_values=range(vv,field(values,"byteOffset"),x.sparse_count*x.width*x.bytes);
                require((x.sparse_indices-bin_offset)%x.sparse_index_bytes==0 && (x.sparse_values-bin_offset)%x.bytes==0,"misaligned sparse accessor");
                double previous=-1;
                for(std::size_t i=0;i<x.sparse_count;++i) {
                    auto n=component(bytes.data()+x.sparse_indices+i*x.sparse_index_bytes,type);
                    require(n>previous && n<x.count,"sparse indices must be sorted, unique and in range"); previous=n;
                }
            }
            accessors.push_back(x);
        }
        for (const auto& x:accessors) if(x.component==5126) {
            for(std::size_t r=0;r<x.count;++r) for(std::size_t c=0;c<x.width;++c)
                require(std::isfinite(value(x,r,c)),"nonfinite accessor value");
        }
        for (const auto& image:list(doc,"images")) {
            require(!image.contains("uri") && image.contains("bufferView"),"external/data URI image unsupported; embed PNG/JPEG in GLB");
            const auto vi=index(image.at("bufferView"),list(doc,"bufferViews").size(),"image bufferView");
            const auto size=field(view(vi),"byteLength"); const auto offset=range(vi,0,size);
            const auto* p=bytes.data()+offset; std::size_t w=0,h=0;
            auto mime=image.at("mimeType").get<std::string>();
            if(mime=="image/png") {
                const std::uint8_t signature[]{137,80,78,71,13,10,26,10};
                require(size>=33 && std::memcmp(p,signature,8)==0 && be32(p+8)==13 && std::memcmp(p+12,"IHDR",4)==0,"invalid PNG header");
                w=be32(p+16); h=be32(p+20);
            } else if(mime=="image/jpeg") {
                require(size>=4 && p[0]==255 && p[1]==216,"invalid JPEG header");
                std::size_t pos=2;
                while(pos<size) {
                    require(p[pos++]==255,"invalid JPEG marker");
                    while(pos<size && p[pos]==255) ++pos;
                    require(pos<size,"truncated JPEG marker"); unsigned marker=p[pos++];
                    if(marker==217 || marker==218) break;
                    if(marker==1 || (marker>=208 && marker<=215)) continue;
                    require(size-pos>=2,"truncated JPEG segment"); std::size_t n=(p[pos]<<8)|p[pos+1];
                    require(n>=2 && n<=size-pos,"invalid JPEG segment length");
                    if(marker>=192 && marker<=207 && marker!=196 && marker!=200 && marker!=204) {
                        require(n>=8,"invalid JPEG frame");
                        require(!w && !h,"multiple JPEG frame definitions unsupported");
                        h=(p[pos+3]<<8)|p[pos+4]; w=(p[pos+5]<<8)|p[pos+6];
                    }
                    pos+=n;
                }
            } else fail("embedded image must be PNG or JPEG");
            require(w && h && w<=limits.image_dimension && h<=limits.image_dimension,"image dimension limit exceeded or invalid image frame");
            require(w<=limits.decoded_bytes/4,"image decoded byte limit exceeded");
            charge(h,w*4);
            const auto pixels=w*h*4;
            charge(2,pixels); // decoder surface, RGBA conversion and output staging
            require(size<=limits.decoded_bytes-pixels,"image encoded/decoded byte limit exceeded");
            image_costs.push_back(pixels+size);
        }
        const auto& textures=list(doc,"textures");
        for(const auto& t:textures) {
            const auto source=index(t.at("source"),list(doc,"images").size(),"texture source");
            // GLTFLoader caches (texture index, color space), not image index.
            // Both linear and sRGB copies retain pixels AND encoded source bytes.
            charge(2,image_costs.at(source));
            charge(1,2048); // texture objects, samplers and cache entries
            if(t.contains("sampler")) index(t.at("sampler"),list(doc,"samplers").size(),"texture sampler");
        }
        for(const auto& m:list(doc,"materials")) {
            if(m.contains("pbrMetallicRoughness")) {
                const auto& p=m["pbrMetallicRoughness"];
                if(p.contains("baseColorFactor")) vector(p["baseColorFactor"],4);
                for(auto key:{"metallicFactor","roughnessFactor"}) if(p.contains(key)) require(number(p[key])>=0 && number(p[key])<=1,"material factor outside [0,1]");
                for(auto key:{"baseColorTexture","metallicRoughnessTexture"}) if(p.contains(key)) index(p[key].at("index"),textures.size(),"material texture");
            }
            for(auto key:{"normalTexture","occlusionTexture","emissiveTexture"}) if(m.contains(key)) index(m[key].at("index"),textures.size(),"material texture");
        }
        const auto& meshes=list(doc,"meshes");
        for(const auto& mesh:meshes) {
            require(!mesh.contains("weights"),"morph weights unsupported");
            const auto& primitives=mesh.at("primitives"); require(primitives.is_array() && !primitives.empty(),"mesh has no primitives");
            for(const auto& p:primitives) {
                require(field(p,"mode",4)==4 && !p.contains("targets"),"only triangle meshes without morph targets are supported");
                require(!p.value("extensions",Json::object()).contains("KHR_draco_mesh_compression"),"Draco compressed geometry unsupported");
                const auto& attrs=p.at("attributes"); require(attrs.is_object(),"invalid attributes");
                const auto& positions=acc(attrs.at("POSITION"));
                require(positions.width==3 && positions.component==5126,"POSITION must be float VEC3");
                for(auto it=attrs.begin();it!=attrs.end();++it) require(acc(it.value()).count==positions.count,"attribute counts differ");
                for(auto it=attrs.begin();it!=attrs.end();++it) {
                    const auto& a=acc(it.value()); const auto& name=it.key();
                    if(name=="NORMAL") require(a.width==3 && a.component==5126,"NORMAL must be float VEC3");
                    if(name=="TANGENT") require(a.width==4 && a.component==5126,"TANGENT must be float VEC4");
                    if(name.rfind("TEXCOORD_",0)==0) require(a.width==2,"TEXCOORD must be VEC2");
                    if(name=="COLOR_0") require(a.width==3 || a.width==4,"COLOR_0 must be VEC3 or VEC4");
                }
                std::size_t count=positions.count;
                if(p.contains("indices")) {
                    const auto& indices=acc(p["indices"]); count=indices.count;
                    require(indices.width==1 && (indices.component==5121 || indices.component==5123 || indices.component==5125),"invalid triangle indices");
                    for(std::size_t i=0;i<indices.count;++i) require(value(indices,i,0)<positions.count,"triangle vertex index out of range");
                }
                require(count%3==0,"triangle index/vertex count is not a multiple of three");
                if(p.contains("material")) index(p["material"],list(doc,"materials").size(),"material");
            }
        }
        nodes();
        animations();
    }
    void nodes() {
        const auto& ns=list(doc,"nodes"); require(ns.size()<=limits.nodes,"node count limit exceeded");
        charge(ns.size(),4096); // transform objects, hierarchy and names
        for(std::size_t i=0;i<ns.size();++i) {
            const auto& n=ns[i]; require(!n.contains("skin") && !n.contains("weights"),"skins/morph weights unsupported");
            require(!n.value("extensions",Json::object()).contains("EXT_mesh_gpu_instancing"),"GPU instancing unsupported");
            if(n.contains("name")) n["name"].get<std::string>();
            if(n.contains("matrix")) {
                vector(n["matrix"],16);
                require(!n.contains("translation") && !n.contains("rotation") && !n.contains("scale"),"node combines matrix and TRS");
            }
            for(auto key:{"translation","scale"}) if(n.contains(key)) vector(n[key],3);
            if(n.contains("rotation")) {
                vector(n["rotation"],4); double norm=0; for(auto v:n["rotation"]) norm+=number(v)*number(v);
                require(std::abs(norm-1)<0.001,"rotation quaternion is not normalized");
            }
            if(n.contains("mesh")) {
                auto mi=index(n["mesh"],list(doc,"meshes").size(),"mesh");
                for(const auto& p:doc["meshes"][mi]["primitives"]) {
                    for(const auto& a:p["attributes"]) charge(acc(a).count,acc(a).width*8);
                    if(p.contains("indices")) charge(acc(p["indices"]).count,8);
                }
            }
            for(const auto& c:list(n,"children")) {
                auto ci=index(c,ns.size(),"child node"); require(ci!=i && parents.emplace(ci,i).second,"node has a cycle or multiple parents");
            }
        }
        // Bound depth and reject cycles even outside the selected scene, before
        // entering the importer's recursive hierarchy construction.
        for(std::size_t i=0;i<ns.size();++i) {
            auto n=i; std::size_t depth=0;
            while(parents.count(n)) { require(++depth<=limits.hierarchy_depth,"hierarchy cycle/depth limit exceeded"); n=parents.at(n); }
        }
        const auto& scenes=list(doc,"scenes"); require(!scenes.empty(),"GLB has no scenes");
        // The vendor instantiates all scenes independently, including shared
        // source nodes. Account for every copy before calling that loader.
        const auto per_scene=budget;
        charge(scenes.size(),1024);
        if(scenes.size()>1) charge(scenes.size()-1,per_scene);
        auto selected=doc.contains("scene")?index(doc["scene"],scenes.size(),"default scene"):0;
        for(const auto& scene:scenes) {
            std::set<std::size_t> roots;
            for(const auto& r:list(scene,"nodes")) { auto ri=index(r,ns.size(),"scene root"); require(!parents.count(ri) && roots.insert(ri).second,"invalid/duplicate scene root"); }
        }
        std::vector<std::size_t> pending;
        for(const auto& r:list(scenes[selected],"nodes")) pending.push_back(natural(r));
        while(!pending.empty()) {
            auto n=pending.back(); pending.pop_back(); reachable.push_back(n);
            for(const auto& c:list(ns[n],"children")) pending.push_back(natural(c));
        }
        std::sort(reachable.begin(),reachable.end());
        for(const auto& n:ns) {
            if(n.contains("camera")) {
                const auto& camera=list(doc,"cameras")[index(n["camera"],list(doc,"cameras").size(),"camera")];
                const auto type=camera.at("type").get<std::string>();
                require(type=="perspective" || type=="orthographic","unsupported camera type");
                const auto& c=camera.at(type); const double near=number(c.at("znear"));
                require(near>=0,"invalid camera near plane");
                if(type=="perspective") {
                    require(near>0 && number(c.at("yfov"))>0 && number(c.at("yfov"))<3.141592653589793,"invalid perspective projection");
                    if(c.contains("aspectRatio")) require(number(c["aspectRatio"])>0,"invalid camera aspect ratio");
                    if(c.contains("zfar")) require(number(c["zfar"])>near,"invalid camera far plane");
                } else require(number(c.at("xmag"))>0 && number(c.at("ymag"))>0 && number(c.at("zfar"))>near,"invalid orthographic projection");
            }
            if(n.value("extensions",Json::object()).contains("KHR_lights_punctual")) {
                const auto& lights=doc.at("extensions").at("KHR_lights_punctual").at("lights");
                const auto& light=lights.at(index(n["extensions"]["KHR_lights_punctual"].at("light"),lights.size(),"punctual light"));
                auto type=light.at("type").get<std::string>(); require(type=="directional" || type=="point" || type=="spot","unsupported light type");
                if(light.contains("color")) { vector(light["color"],3); for(auto v:light["color"]) require(number(v)>=0,"invalid light color"); }
                if(light.contains("intensity")) require(number(light["intensity"])>=0,"invalid light intensity");
                if(light.contains("range")) require(number(light["range"])>0,"invalid light range");
                auto spot=light.value("spot",Json::object()); double inner=spot.value("innerConeAngle",0.0), outer=spot.value("outerConeAngle",0.7853981633974483);
                require(std::isfinite(inner) && std::isfinite(outer) && inner>=0 && inner<outer && outer<=1.5707963267948966,"invalid light cone");
            }
        }
    }
    void animations() {
        std::size_t ai=0;
        for(const auto& animation:list(doc,"animations")) {
            const auto& samplers=list(animation,"samplers"); const auto& channels=list(animation,"channels");
            require(!samplers.empty() && !channels.empty(),"animation has no channels/samplers");
            for(std::size_t si=0;si<samplers.size();++si) {
                const auto& s=samplers[si]; auto mode=s.value("interpolation","LINEAR");
                const auto label="clip "+std::to_string(ai)+" ('"+animation.value("name","")+"') sampler "+std::to_string(si);
                require(mode=="LINEAR" || mode=="STEP",label+": unsupported "+mode+" interpolation; bake/sample in Blender and export LINEAR or STEP");
                const auto& times=acc(s.at("input")); const auto& output=acc(s.at("output"));
                require(times.component==5126 && times.width==1 && output.component==5126 && output.count==times.count,label+": invalid time/value accessors");
                for(std::size_t i=0;i<times.count;++i) require(value(times,i,0)>=0 && (i==0 || value(times,i,0)>value(times,i-1,0)),label+": times must be finite, nonnegative and strictly increasing");
            }
            std::set<std::pair<std::size_t,std::string>> targets;
            for(const auto& c:channels) {
                auto si=index(c.at("sampler"),samplers.size(),"animation sampler");
                const auto& target=c.at("target"); auto ni=index(target.at("node"),list(doc,"nodes").size(),"animation target node");
                auto path=target.at("path").get<std::string>();
                require(path=="translation" || path=="rotation" || path=="scale","unsupported animation path "+path+"; bake transform animation in Blender");
                require(!doc["nodes"][ni].contains("matrix"),"animation target uses matrix instead of TRS");
                require(targets.emplace(ni,path).second,"duplicate animation channel target");
                const auto& output=acc(samplers[si].at("output")); require(output.width==(path=="rotation"?4:3),"animation output width mismatch");
                charge(output.count,output.width*8+8); // copied track values/times per channel
                charge(output.count,5*sizeof(double)); // immutable transport samples
                if(path=="rotation") for(std::size_t i=0;i<output.count;++i) {
                    double norm=0; for(std::size_t k=0;k<4;++k) norm+=value(output,i,k)*value(output,i,k);
                    require(std::abs(norm-1)<0.001,"animation rotation quaternion is not normalized");
                }
            }
            ++ai;
        }
    }
};
std::atomic<std::uint64_t> next_generation{1};
Lookup lookup(const auto& items,const std::string& name) {
    Lookup result;
    for(const auto& item:items) if(item.name==name) result.candidates.push_back(item.id);
    if(!result.candidates.empty()) result.status=result.candidates.size()==1?Lookup::Result::found:Lookup::Result::ambiguous;
    return result;
}
} // namespace

Scene::Scene(Now now):now_(std::move(now)),state_(std::make_unique<SceneRuntime>()) {
    if(!now_) throw std::invalid_argument("Blender transport requires a monotonic clock");
}
Scene::~Scene()=default;
bool Scene::open(const std::filesystem::path& path,std::string& error,const ImportLimits& limits) {
    try {
        auto extension=path.extension().string();
        std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return std::tolower(c);});
        require(extension==".glb","expected a local .glb file");
        std::ifstream input(path,std::ios::binary|std::ios::ate); require(bool(input),"cannot open "+path.string());
        const auto size=input.tellg(); require(size>=0 && std::uint64_t(size)<=limits.encoded_bytes,"encoded byte limit exceeded");
        Bytes bytes(static_cast<std::size_t>(size)); input.seekg(0);
        require(bool(input.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()))),"failed to read complete GLB");
        return open_bytes(bytes,error,limits);
    } catch(const std::exception& e) { error=e.what(); return false; }
}
bool Scene::open_bytes(const Bytes& bytes,std::string& error,const ImportLimits& limits) {
    try {
        Preflight checked(bytes,limits);
        threepp::GLTFLoader loader;
        auto loaded=loader.load(bytes); // exactly the bytes validated above, no path re-read
        require(loaded && loaded->scene,"loader could not construct scene");
        auto candidate=std::make_unique<SceneRuntime>(); candidate->model=std::move(*loaded);
        const auto& nodes=list(checked.doc,"nodes");
        for(auto index:checked.reachable) {
            require(candidate->model.nodes.count(static_cast<int>(index)),"loader omitted source node "+std::to_string(index));
            std::optional<std::uint32_t> parent;
            if(checked.parents.count(index)) parent=checked.parents.at(index);
            candidate->parts.push_back({{0,static_cast<std::uint32_t>(index)},nodes[index].value("name",""),parent});
            const auto& object=*candidate->model.nodes.at(static_cast<int>(index));
            candidate->rest.emplace(index,SceneRuntime::Transform{
                {object.position.x,object.position.y,object.position.z},
                {object.scale.x,object.scale.y,object.scale.z},
                {object.quaternion.x,object.quaternion.y,object.quaternion.z,object.quaternion.w},object.visible});
            const auto& n=nodes[index];
            if(n.contains("camera")) {
                const auto& camera=checked.doc["cameras"][natural(n["camera"])];
                CameraDefinition c; c.node.index=index; c.perspective=camera["type"]=="perspective";
                const auto& data=camera[c.perspective?"perspective":"orthographic"];
                c.near=data["znear"]; c.far=data.value("zfar",std::numeric_limits<double>::infinity());
                if(c.perspective) { c.yfov=data["yfov"]; c.aspect=data.value("aspectRatio",0.0); }
                else { c.xmag=data["xmag"]; c.ymag=data["ymag"]; }
                candidate->cameras.push_back(c);
            }
            if(n.value("extensions",Json::object()).contains("KHR_lights_punctual")) {
                const auto li=natural(n["extensions"]["KHR_lights_punctual"]["light"]);
                const auto& data=checked.doc["extensions"]["KHR_lights_punctual"]["lights"][li];
                LightDefinition l; l.node.index=index; auto kind=data.at("type").get<std::string>();
                l.kind=kind=="directional"?LightDefinition::Kind::directional:kind=="point"?LightDefinition::Kind::point:LightDefinition::Kind::spot;
                if(data.contains("color")) for(int i=0;i<3;++i) l.color[i]=data["color"][i];
                l.intensity=data.value("intensity",1.0); l.range=data.value("range",0.0);
                auto spot=data.value("spot",Json::object()); l.inner_cone=spot.value("innerConeAngle",0.0); l.outer_cone=spot.value("outerConeAngle",0.7853981633974483);
                candidate->lights.push_back(l);
            }
        }
        const auto& animations=list(checked.doc,"animations");
        require(candidate->model.animations.size()==animations.size(),"loader omitted animation clip");
        for(std::size_t i=0;i<animations.size();++i) {
            const auto& animation=animations[i];
            std::vector<SceneRuntime::Channel> channels;
            double duration=0;
            for(const auto& source:list(animation,"channels")) {
                const auto& sampler=animation["samplers"][natural(source["sampler"])];
                const auto& times=checked.acc(sampler["input"]);
                const auto& values=checked.acc(sampler["output"]);
                SceneRuntime::Channel channel;
                channel.node=natural(source["target"]["node"]);
                const auto path=source["target"]["path"].get<std::string>();
                channel.path=path=="translation" ? SceneRuntime::Channel::Path::position :
                    path=="rotation" ? SceneRuntime::Channel::Path::rotation : SceneRuntime::Channel::Path::scale;
                channel.step=sampler.value("interpolation","LINEAR")=="STEP";
                channel.times.reserve(times.count);
                channel.values.reserve(times.count);
                for(std::size_t key=0;key<times.count;++key) {
                    channel.times.push_back(checked.value(times,key,0));
                    std::array<double,4> value{};
                    for(std::size_t axis=0;axis<values.width;++axis) value[axis]=checked.value(values,key,axis);
                    channel.values.push_back(value);
                }
                duration=std::max(duration,channel.times.back());
                channels.push_back(std::move(channel));
            }
            candidate->clips.push_back({{0,static_cast<std::uint32_t>(i),Handle::Kind::clip},animation.value("name",""),duration});
            candidate->channels.push_back(std::move(channels));
        }
        candidate->model.scene->updateMatrixWorld(true);
        // Allocate identity only after every fallible construction/validation step.
        candidate->generation=next_generation.fetch_add(1);
        for(auto& p:candidate->parts) p.id.generation=candidate->generation;
        for(auto& c:candidate->clips) c.id.generation=candidate->generation;
        for(auto& c:candidate->cameras) c.node.generation=candidate->generation;
        for(auto& l:candidate->lights) l.node.generation=candidate->generation;
        state_.swap(candidate); error.clear(); return true;
    } catch(const std::exception& e) { error=e.what(); return false; }
}
std::uint64_t Scene::generation() const { return state_->generation; }
const std::vector<Part>& Scene::parts() const { return state_->parts; }
const std::vector<Clip>& Scene::clips() const { return state_->clips; }
const std::vector<CameraDefinition>& Scene::cameras() const { return state_->cameras; }
const std::vector<LightDefinition>& Scene::lights() const { return state_->lights; }
Lookup Scene::find_part(const std::string& name) const { return lookup(parts(),name); }
Lookup Scene::find_clip(const std::string& name) const { return lookup(clips(),name); }
bool Scene::valid_part(Handle h) const { return h.kind==Handle::Kind::part && h.generation==generation() && state_->model.nodes.count(h.index); }
bool Scene::valid_clip(Handle h) const { return h.kind==Handle::Kind::clip && h.generation==generation() && h.index<clips().size(); }
std::optional<Pose> Scene::pose(Handle h) const {
    if(!valid_part(h)) return {};
    const auto& o=*state_->model.nodes.at(h.index); Pose p;
    p.position={o.position.x,o.position.y,o.position.z}; p.scale={o.scale.x,o.scale.y,o.scale.z};
    p.quaternion={o.quaternion.x,o.quaternion.y,o.quaternion.z,o.quaternion.w};
    std::copy(o.matrixWorld->elements.begin(),o.matrixWorld->elements.end(),p.world.begin());
    p.visible=o.visible;
    p.effective_visible=true;
    for(auto* ancestor=&o;ancestor;ancestor=ancestor->parent) {
        if(!ancestor->visible) { p.effective_visible=false; break; }
    }
    return p;
}
SceneRuntime& Scene::runtime() { return *state_; }
} // namespace freej::blender
