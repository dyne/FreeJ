#include "blender_backend.hpp"

#include <Ray.h>
#include <threepp/cameras/Camera.hpp>
#include <threepp/cameras/OrthographicCamera.hpp>
#include <threepp/core/BufferGeometry.hpp>
#include <threepp/lights/DirectionalLight.hpp>
#include <threepp/lights/HemisphereLight.hpp>
#include <threepp/lights/PointLight.hpp>
#include <threepp/lights/SpotLight.hpp>
#include <threepp/materials/MeshBasicMaterial.hpp>
#include <threepp/materials/MeshStandardMaterial.hpp>
#include <threepp/objects/Mesh.hpp>
#include <threepp/textures/Texture.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <unordered_map>

namespace freej::blender {
namespace {

using Clock = std::chrono::steady_clock;
constexpr int samples = 4;
constexpr float degrees = 180.0f / 3.14159265358979323846f;

int dimension(unsigned value) {
    if (!value || value > 8192) throw std::invalid_argument("invalid Ray render dimension");
    return static_cast<int>(value);
}

void copy_color(float (&dst)[3], const threepp::Color& color, float scale = 1.f) {
    dst[0] = color.r * scale;
    dst[1] = color.g * scale;
    dst[2] = color.b * scale;
}

void copy_vector(float (&dst)[3], const threepp::Vector3& vector) {
    dst[0] = vector.x;
    dst[1] = vector.y;
    dst[2] = vector.z;
}

Ray::camera_desc_t camera_description(threepp::Camera& camera) {
    camera.updateMatrixWorld(true);
    const auto& world = camera.matrixWorld->elements;
    const auto& projection = camera.projectionMatrix.elements;
    Ray::camera_desc_t desc;
    copy_vector(desc.origin, {world[12], world[13], world[14]});
    copy_vector(desc.fwd, threepp::Vector3(-world[8], -world[9], -world[10]).normalize());
    copy_vector(desc.up, threepp::Vector3(world[4], world[5], world[6]).normalize());
    desc.projection_aspect = projection[5] / projection[0];
    if (const auto* ortho = dynamic_cast<const threepp::OrthographicCamera*>(&camera)) {
        desc.type = Ray::eCamType::Ortho;
        desc.ortho_height = 2.f / projection[5];
        desc.clip_start = ortho->nearPlane;
        desc.clip_end = ortho->farPlane;
    } else {
        desc.fov = 2.f * std::atan(1.f / projection[5]) * degrees;
        desc.clip_start = projection[14] / (projection[10] - 1.f);
        if (projection[10] < -1.f) desc.clip_end = projection[14] / (projection[10] + 1.f);
    }
    desc.filter = Ray::ePixelFilter::Box;
    desc.no_background = true;
    desc.max_total_depth = 2;
    desc.min_total_depth = 2;
    desc.min_transp_depth = 8;
    return desc;
}

Ray::TextureHandle texture(Ray::SceneBase& scene, const std::shared_ptr<threepp::Texture>& map,
                           bool srgb, int channel = -1, float cutoff = 0.f, float opacity = 1.f) {
    if (!map) return Ray::InvalidTextureHandle;
    const auto& image = map->image();
    const auto channels = image.channels();
    if (channels != 3 && channels != 4) return Ray::InvalidTextureHandle;
    const auto& bytes = image.data<unsigned char>();
    Ray::tex_desc_t desc{};
    desc.name = map->name;
    desc.w = image.width();
    desc.h = image.height();
    desc.is_srgb = srgb;
    desc.is_normalmap = !srgb && channel == -1;
    desc.generate_mipmaps = map->generateMipmaps;
    desc.force_no_compression = true;
    desc.format = channel >= 0 ? Ray::eTextureFormat::R8 :
                  channels == 3 ? Ray::eTextureFormat::RGB888 : Ray::eTextureFormat::RGBA8888;

    // Ray's image rows begin at v=0. Preserve the GLTFLoader/threepp UV
    // convention by applying the same upload flip as the GL renderer.
    const std::size_t row = std::size_t(desc.w) * channels;
    std::vector<std::uint8_t> pixels;
    if (channel >= 0) {
        if (channel >= static_cast<int>(channels)) return Ray::InvalidTextureHandle;
        pixels.resize(std::size_t(desc.w) * desc.h);
        for (int y = 0; y < desc.h; ++y) {
            const auto* src = bytes.data() + row * (map->flipY ? desc.h - y - 1 : y);
            for (int x = 0; x < desc.w; ++x) {
                auto value = src[x * channels + channel];
                if (cutoff > 0) value = value * opacity >= cutoff * 255.f ? 255 : 0;
                pixels[std::size_t(y) * desc.w + x] = value;
            }
        }
        desc.data = pixels;
    } else if (map->flipY) {
        pixels.resize(bytes.size());
        for (int y = 0; y < desc.h; ++y) {
            std::copy_n(bytes.data() + row * (desc.h - y - 1), row, pixels.data() + row * y);
        }
        desc.data = pixels;
    } else {
        desc.data = bytes;
    }
    return scene.AddTexture(desc);
}

Ray::scalar_input_t opacity(Ray::SceneBase& scene, const threepp::Material& mat,
                             const std::shared_ptr<threepp::Texture>& map) {
    if (!mat.transparent && mat.alphaTest <= 0) return {1, Ray::InvalidTextureHandle};
    const auto alpha = texture(scene, map, false, 3, mat.alphaTest, mat.opacity);
    if (mat.alphaTest > 0) {
        return {alpha != Ray::InvalidTextureHandle || mat.opacity >= mat.alphaTest ? 1.f : 0.f, alpha};
    }
    return {mat.opacity, alpha};
}

Ray::MaterialHandle material(Ray::SceneBase& scene, const threepp::Material& source) {
    if (const auto* mat = dynamic_cast<const threepp::MeshBasicMaterial*>(&source)) {
        Ray::shading_node_desc_t emitter{};
        emitter.type = Ray::eShadingNode::Emissive;
        copy_color(emitter.base_color.color, mat->color);
        emitter.base_color.texture = texture(scene, mat->map, true);
        const auto color = scene.AddMaterial(emitter);
        const auto alpha = opacity(scene, *mat, mat->map);
        if (alpha.value == 1.f && alpha.texture == Ray::InvalidTextureHandle) return color;
        Ray::shading_node_desc_t transparent{};
        transparent.type = Ray::eShadingNode::Transparent;
        Ray::shading_node_desc_t mix{};
        mix.type = Ray::eShadingNode::Mix;
        mix.ior = 0;
        mix.strength = alpha.value;
        mix.base_color.texture = alpha.texture;
        mix.mix_materials[0] = scene.AddMaterial(transparent);
        mix.mix_materials[1] = color;
        return scene.AddMaterial(mix);
    }
    Ray::principled_mat_desc_t desc;
    if (const auto* mat = dynamic_cast<const threepp::MeshStandardMaterial*>(&source)) {
        copy_color(desc.base_color.color, mat->color);
        desc.base_color.texture = texture(scene, mat->map, true);
        desc.metallic = {mat->metalness, texture(scene, mat->metalnessMap, false, 2)};
        desc.roughness = {mat->roughness, texture(scene, mat->roughnessMap, false, 1)};
        desc.normal_map = {mat->normalScale.x, texture(scene, mat->normalMap, false)};
        copy_color(desc.emission.color.color, mat->emissive);
        desc.emission.color.texture = texture(scene, mat->emissiveMap, true);
        desc.emission.strength = mat->emissiveIntensity;
        desc.alpha = opacity(scene, *mat, mat->map);
    }
    return scene.AddMaterial(desc);
}

template<class T>
void copy_vertices(const threepp::BufferAttribute& attribute, int count, int size, std::vector<float>& result) {
    const auto& src = static_cast<const threepp::TypedBufferAttribute<T>&>(attribute);
    for (int i = 0; i < count; ++i) {
        const float values[] = {float(src.getX(i)), float(src.getY(i)), size == 3 ? float(src.getZ(i)) : 0.f};
        for (int axis = 0; axis < size; ++axis) {
            result[std::size_t(i) * size + axis] = attribute.normalized()
                ? threepp::denormalize(values[axis], attribute.type()) : values[axis];
        }
    }
}

std::vector<float> vertex_data(const threepp::BufferAttribute* attr, int count, int size) {
    std::vector<float> result(std::size_t(count) * size);
    if (!attr) return result;
    if (attr->itemSize() < size || attr->count() != count) throw std::runtime_error("invalid Ray mesh attribute");
    using enum threepp::AttributeType;
    switch (attr->type()) {
        case Float: copy_vertices<float>(*attr, count, size, result); break;
        case UInt32: copy_vertices<unsigned int>(*attr, count, size, result); break;
        case UInt16: copy_vertices<std::uint16_t>(*attr, count, size, result); break;
        case Int16: copy_vertices<std::int16_t>(*attr, count, size, result); break;
        case UInt8: copy_vertices<std::uint8_t>(*attr, count, size, result); break;
        case Int8: copy_vertices<std::int8_t>(*attr, count, size, result); break;
    }
    return result;
}

Ray::MeshHandle mesh(Ray::SceneBase& scene, threepp::Mesh& source) {
    auto geo = source.geometry();
    if (!geo) return Ray::InvalidMeshHandle;
    const auto* positions = geo->getAttribute("position");
    if (!positions || positions->count() < 3) return Ray::InvalidMeshHandle;
    if (!geo->getAttribute("normal")) geo->computeVertexNormals();
    const auto count = positions->count();
    const auto vertices = vertex_data(positions, count, 3);
    const auto normals = vertex_data(geo->getAttribute("normal"), count, 3);
    const auto uvs = vertex_data(geo->getAttribute("uv"), count, 2);
    const auto* index = geo->getIndex();
    std::vector<std::uint32_t> indices(index ? index->count() : count);
    if (index) {
        for (std::size_t i = 0; i < indices.size(); ++i) indices[i] = index->getX(i);
    } else {
        std::iota(indices.begin(), indices.end(), 0u);
    }

    std::vector<Ray::mat_group_desc_t> groups;
    const auto add_group = [&](const std::shared_ptr<threepp::Material>& mat, size_t start, size_t length) {
        if (!mat || !mat->visible) return;
        const auto handle = material(scene, *mat);
        groups.emplace_back(handle, mat->side == threepp::Side::Double ? handle : Ray::InvalidMaterialHandle,
                            start, length);
    };
    if (source.materials().size() == 1) {
        add_group(source.material(), 0, indices.size());
    } else {
        for (const auto& group : geo->groups) {
            add_group(source.materials().at(group.materialIndex), group.start, group.count);
        }
    }
    if (groups.empty()) return Ray::InvalidMeshHandle;
    Ray::mesh_desc_t data{};
    data.name = source.name;
    data.prim_type = Ray::ePrimType::TriangleList;
    data.vtx_positions = {vertices, 0, 3};
    data.vtx_normals = {normals, 0, 3};
    data.vtx_uvs = {uvs, 0, 2};
    data.vtx_indices = indices;
    data.groups = groups;
    return scene.AddMesh(data);
}

Ray::LightHandle light(Ray::SceneBase& scene, threepp::Light& source) {
    const auto& world = source.matrixWorld->elements;
    const threepp::Vector3 pos(world[12], world[13], world[14]);
    const auto direction = [&](const threepp::Object3D& target) {
        const auto& transform = target.matrixWorld->elements;
        return threepp::Vector3(transform[12], transform[13], transform[14]).sub(pos).normalize();
    };
    if (auto* sun = dynamic_cast<threepp::DirectionalLight*>(&source)) {
        Ray::directional_light_desc_t desc;
        copy_color(desc.color, sun->color, sun->intensity);
        copy_vector(desc.direction, direction(sun->target()));
        return scene.AddLight(desc);
    }
    if (auto* spot = dynamic_cast<threepp::SpotLight*>(&source)) {
        Ray::spot_light_desc_t desc;
        copy_color(desc.color, spot->color, spot->intensity);
        copy_vector(desc.position, pos);
        copy_vector(desc.direction, direction(spot->target()));
        desc.radius = 0;
        desc.spot_size = 2.f * spot->angle * degrees;
        desc.spot_blend = spot->penumbra;
        return scene.AddLight(desc);
    }
    if (auto* point = dynamic_cast<threepp::PointLight*>(&source)) {
        Ray::sphere_light_desc_t desc;
        copy_color(desc.color, point->color, point->intensity);
        copy_vector(desc.position, pos);
        desc.radius = 0;
        return scene.AddLight(desc);
    }
    return Ray::InvalidLightHandle;
}

std::uint32_t byte(float value) {
    return std::isfinite(value) ? static_cast<std::uint32_t>(std::lround(255.f * std::clamp(value, 0.f, 1.f))) : 0;
}

float srgb(float value) {
    if (value <= 0.0031308f) return value * 12.92f;
    return 1.055f * std::pow(value, 1.f / 2.4f) - .055f;
}

} // namespace

struct OffscreenRenderer::Impl {
    struct Instance {
        Ray::MeshHandle mesh = Ray::InvalidMeshHandle;
        Ray::MeshInstanceHandle handle = Ray::InvalidMeshInstanceHandle;
        std::array<float, 16> world{};
        bool visible = false;
    };

    std::unique_ptr<Ray::RendererBase> renderer;
    std::unique_ptr<Ray::SceneBase> scene;
    std::unordered_map<unsigned int, Instance> instances;
    std::vector<Ray::LightHandle> lights;
    std::string scene_id;
    Ray::CameraHandle camera{};
    int width;
    int height;
    double copy_ms{};

    Impl(unsigned w, unsigned h) : width(dimension(w)), height(dimension(h)) {
        Ray::settings_t settings;
        settings.w = width;
        settings.h = height;
        settings.use_tex_compression = false;
        renderer.reset(Ray::CreateRenderer(settings, &Ray::g_null_log, Ray::parallel_for_serial,
                                           Ray::RendererCPU | Ray::eRendererType::SIMD_AVX512));
        if (!renderer) throw std::runtime_error("Ray found no compatible CPU renderer");
    }

    void update(threepp::Object3D& root, const Ray::camera_desc_t& view) {
        if (!scene || scene_id != root.uuid) {
            scene.reset(renderer->CreateScene());
            camera = scene->AddCamera(view);
            scene->set_current_cam(camera);
            instances.clear();
            lights.clear();
        } else {
            scene->SetCamera(camera, view);
            for (const auto handle : lights) scene->RemoveLight(handle);
            lights.clear();
        }
        scene_id.clear(); // discard a partly converted scene if a resource upload throws
        for (auto& entry : instances) entry.second.visible = false;
        Ray::environment_desc_t env{};
        env.importance_sample = false;
        root.updateMatrixWorld(true);
        root.traverseVisible([&](threepp::Object3D& object) {
            if (auto* surface = dynamic_cast<threepp::Mesh*>(&object)) {
                auto [it, inserted] = instances.try_emplace(surface->id);
                auto& instance = it->second;
                if (inserted) instance.mesh = mesh(*scene, *surface);
                if (instance.mesh != Ray::InvalidMeshHandle) {
                    const auto& transform = *surface->matrixWorld;
                    if (transform.determinant() == 0.f) return;
                    const auto& world = transform.elements;
                    instance.visible = true;
                    if (instance.handle == Ray::InvalidMeshInstanceHandle) {
                        instance.handle = scene->AddMeshInstance({world.data(), instance.mesh});
                    } else if (world != instance.world) {
                        scene->SetMeshInstanceTransform(instance.handle, world.data());
                    }
                    instance.world = world;
                }
            } else if (auto* hemi = dynamic_cast<threepp::HemisphereLight*>(&object)) {
                copy_color(env.env_col, hemi->color, hemi->intensity);
            } else if (auto* lamp = dynamic_cast<threepp::Light*>(&object)) {
                const auto handle = light(*scene, *lamp);
                if (handle != Ray::InvalidLightHandle) lights.push_back(handle);
            }
        });
        for (auto& entry : instances) {
            auto& instance = entry.second;
            if (!instance.visible && instance.handle != Ray::InvalidMeshInstanceHandle) {
                scene->RemoveMeshInstance(instance.handle);
                instance.handle = Ray::InvalidMeshInstanceHandle;
            }
        }
        scene->SetEnvironment(env);
        scene->Finalize();
        scene_id = root.uuid;
    }
};

OffscreenRenderer::OffscreenRenderer(unsigned width, unsigned height, bool)
    : impl_(std::make_unique<Impl>(width, height)) {}

OffscreenRenderer::~OffscreenRenderer() = default;

std::vector<std::uint32_t> OffscreenRenderer::render(threepp::Object3D& root, threepp::Camera& camera) {
    auto& p = *impl_;
    p.update(root, camera_description(camera));
    p.renderer->Clear({});
    Ray::RegionContext region({0, 0, p.width, p.height});
    for (int i = 0; i < samples; ++i) p.renderer->RenderScene(*p.scene, region);
    const auto start = Clock::now();
    const auto image = p.renderer->get_raw_pixels_ref();
    std::vector<std::uint32_t> result(std::size_t(p.width) * p.height);
    for (int y = 0; y < p.height; ++y) {
        for (int x = 0; x < p.width; ++x) {
            const auto& pixel = image.ptr[std::size_t(y) * image.pitch + x].v;
            const auto alpha = byte(pixel[3]);
            if (alpha) {
                result[std::size_t(y) * p.width + x] = (alpha << 24) |
                    (byte(srgb(pixel[0] / pixel[3])) << 16) |
                    (byte(srgb(pixel[1] / pixel[3])) << 8) | byte(srgb(pixel[2] / pixel[3]));
            }
        }
    }
    p.copy_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    return result;
}

void OffscreenRenderer::resize(unsigned width, unsigned height) {
    const auto w = dimension(width);
    const auto h = dimension(height);
    impl_->renderer->Resize(w, h);
    impl_->width = w;
    impl_->height = h;
}

std::string OffscreenRenderer::renderer_name() const {
    return "Ray " + std::string(impl_->renderer->device_name());
}

std::uintptr_t OffscreenRenderer::context_id() const {
    return reinterpret_cast<std::uintptr_t>(impl_->renderer.get());
}

double OffscreenRenderer::readback_ms() const { return impl_->copy_ms; }

} // namespace freej::blender
