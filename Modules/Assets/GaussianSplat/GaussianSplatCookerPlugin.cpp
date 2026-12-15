#include <fstream>

#include <Lyra/Assets.hpp>
#include <Lyra/Utilities.hpp>

using namespace lyra;

static Logger get_logger()
{
    static Logger logger = create_logger("GaussianSplatCooker", LogLevel::trace);
    return logger;
}

static float sigmoid_f(float x)
{
    return 1.0f / (1.0f + std::exp(-std::clamp(x, -20.0f, 20.0f)));
}

static float compute_3sigma_radius(const Vector3& scale)
{
    const float max_s = std::max({scale.x, scale.y, scale.z, 1e-5f});
    return 3.0f * max_s;
}

struct PLYProperty
{
    String name;
    String type;
    usize  offset = 0;
    usize  size   = 4;
};

static usize ply_type_size(StringView type)
{
    if (type == "float" || type == "float32" || type == "int" || type == "int32" || type == "uint" || type == "uint32") {
        return 4;
    }
    if (type == "double" || type == "float64") {
        return 8;
    }
    if (type == "uchar" || type == "uint8" || type == "char" || type == "int8") {
        return 1;
    }
    if (type == "ushort" || type == "uint16" || type == "short" || type == "int16") {
        return 2;
    }
    return 0;
}

static float read_ply_float(const ubyte* ptr, const PLYProperty& prop)
{
    if (prop.type == "float" || prop.type == "float32") {
        float v = 0.0f;
        std::memcpy(&v, ptr + prop.offset, sizeof(float));
        return v;
    }
    if (prop.type == "double" || prop.type == "float64") {
        double v = 0.0;
        std::memcpy(&v, ptr + prop.offset, sizeof(double));
        return static_cast<float>(v);
    }
    if (prop.type == "uchar" || prop.type == "uint8") {
        return static_cast<float>(ptr[prop.offset]) / 255.0f;
    }
    return 0.0f;
}

static bool parse_ply_file(const Path& source_path, GaussianSplatAsset& out_asset)
{
    std::ifstream file(source_path, std::ios::binary);
    if (!file.is_open()) {
        get_logger()->error("Failed to open PLY file: {}", source_path.string());
        return false;
    }

    String              line;
    bool                is_binary_le = false;
    bool                in_vertex    = false;
    uint                vertex_count = 0;
    usize               stride       = 0;
    Vector<PLYProperty> props;

    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line == "end_header") {
            break;
        }
        std::istringstream iss(line);
        String             tok;
        iss >> tok;
        if (tok == "format") {
            String fmt;
            iss >> fmt;
            is_binary_le = (fmt == "binary_little_endian");
        } else if (tok == "element") {
            String elem_name;
            uint   count = 0;
            iss >> elem_name >> count;
            in_vertex = (elem_name == "vertex");
            if (in_vertex) {
                vertex_count = count;
            }
        } else if (tok == "property" && in_vertex) {
            String ptype, pname;
            iss >> ptype >> pname;
            const usize sz = ply_type_size(ptype);
            if (sz == 0) {
                get_logger()->error("Unsupported PLY property type '{}' for '{}'", ptype, pname);
                return false;
            }
            props.push_back(PLYProperty{pname, ptype, stride, sz});
            stride += sz;
        }
    }

    if (!is_binary_le || vertex_count == 0 || stride == 0) {
        get_logger()->error("PLY must be non-empty binary_little_endian: {}", source_path.string());
        return false;
    }

    HashMap<String, usize> prop_map;
    for (usize i = 0; i < props.size(); ++i) {
        prop_map[props[i].name] = i;
    }

    auto find_prop = [&](CString name) -> int {
        auto it = prop_map.find(name);
        return (it != prop_map.end()) ? static_cast<int>(it->second) : -1;
    };

    const int ix = find_prop("x"), iy = find_prop("y"), iz = find_prop("z");
    if (ix < 0 || iy < 0 || iz < 0) {
        get_logger()->error("PLY missing x/y/z position properties: {}", source_path.string());
        return false;
    }

    const int idc0 = find_prop("f_dc_0"), idc1 = find_prop("f_dc_1"), idc2 = find_prop("f_dc_2");
    const int iop = find_prop("opacity");
    const int is0 = find_prop("scale_0"), is1 = find_prop("scale_1"), is2 = find_prop("scale_2");
    const int ir0 = find_prop("rot_0"), ir1 = find_prop("rot_1"), ir2 = find_prop("rot_2"), ir3 = find_prop("rot_3");

    Vector<int> rest_indices;
    for (uint i = 0; i < 45u; ++i) {
        const String pname = "f_rest_" + std::to_string(i);
        const int    idx   = find_prop(pname.c_str());
        if (idx < 0) {
            break;
        }
        rest_indices.push_back(idx);
    }

    uint sh_degree = 0;
    if (rest_indices.size() >= 45) {
        sh_degree = 3;
    } else if (rest_indices.size() >= 24) {
        sh_degree = 2;
    } else if (rest_indices.size() >= 9) {
        sh_degree = 1;
    }

    const uint coeffs_per_splat = get_gaussian_sh_rest_coeff_count(sh_degree);
    const uint f4_stride        = get_gaussian_sh_rest_float4_stride(sh_degree);

    Vector<ubyte> raw_data(static_cast<usize>(vertex_count) * stride);
    if (!file.read(reinterpret_cast<char*>(raw_data.data()), static_cast<std::streamsize>(raw_data.size()))) {
        get_logger()->error("Truncated PLY binary vertex data: {}", source_path.string());
        return false;
    }

    out_asset.splats.resize(vertex_count);
    out_asset.sh_degree = sh_degree;
    out_asset.sh_rest.assign(static_cast<usize>(vertex_count) * f4_stride, Vector4(0.0f));
    out_asset.bounds = Bounds3D();

    for (uint i = 0; i < vertex_count; ++i) {
        const ubyte* ptr = raw_data.data() + static_cast<usize>(i) * stride;

        const Vector3 pos(
            read_ply_float(ptr, props[ix]),
            read_ply_float(ptr, props[iy]),
            read_ply_float(ptr, props[iz]));

        const Vector3 scale(
            is0 >= 0 ? std::exp(read_ply_float(ptr, props[is0])) : 0.01f,
            is1 >= 0 ? std::exp(read_ply_float(ptr, props[is1])) : 0.01f,
            is2 >= 0 ? std::exp(read_ply_float(ptr, props[is2])) : 0.01f);

        const float opacity = iop >= 0 ? sigmoid_f(read_ply_float(ptr, props[iop])) : 1.0f;

        // INRIA PLY stores quaternion as (rot_0=w, rot_1=x, rot_2=y, rot_3=z)
        Vector4 quat(0.0f, 0.0f, 0.0f, 1.0f);
        if (ir0 >= 0 && ir1 >= 0 && ir2 >= 0 && ir3 >= 0) {
            quat = Vector4(
                read_ply_float(ptr, props[ir1]),
                read_ply_float(ptr, props[ir2]),
                read_ply_float(ptr, props[ir3]),
                read_ply_float(ptr, props[ir0]));
            const float len = glm::length(quat);
            quat            = (len > 1e-6f) ? (quat / len) : Vector4(0.0f, 0.0f, 0.0f, 1.0f);
        }

        const Vector3 sh0(
            idc0 >= 0 ? read_ply_float(ptr, props[idc0]) : 0.0f,
            idc1 >= 0 ? read_ply_float(ptr, props[idc1]) : 0.0f,
            idc2 >= 0 ? read_ply_float(ptr, props[idc2]) : 0.0f);

        const float radius = compute_3sigma_radius(scale);

        GPUGaussianSplat& dst = out_asset.splats[i];
        dst.position_radius   = Vector4(pos, radius);
        dst.scale_opacity     = Vector4(scale, opacity);
        dst.rotation          = quat;
        dst.sh0_flags         = Vector4(sh0, 0.0f);

        out_asset.bounds.expand(pos - Vector3(radius));
        out_asset.bounds.expand(pos + Vector3(radius));

        if (sh_degree > 0u) {
            const usize base_f4 = static_cast<usize>(i) * f4_stride;
            for (uint c = 0; c < coeffs_per_splat; ++c) {
                // INRIA PLY stores f_rest planar: [R0..Rk-1, G0..Gk-1, B0..Bk-1]
                const float r       = read_ply_float(ptr, props[rest_indices[c]]);
                const float g       = read_ply_float(ptr, props[rest_indices[coeffs_per_splat + c]]);
                const float b       = read_ply_float(ptr, props[rest_indices[2u * coeffs_per_splat + c]]);
                const float vals[3] = {r, g, b};
                for (uint ch = 0; ch < 3u; ++ch) {
                    const uint s                                   = c * 3u + ch;
                    out_asset.sh_rest[base_f4 + (s >> 2u)][s & 3u] = vals[ch];
                }
            }
        }
    }

    return true;
}

static bool parse_splat_file(const Path& source_path, GaussianSplatAsset& out_asset)
{
    std::ifstream file(source_path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        get_logger()->error("Failed to open .splat file: {}", source_path.string());
        return false;
    }

    const usize file_size = static_cast<usize>(file.tellg());
    file.seekg(0, std::ios::beg);

    constexpr usize SPLAT_RECORD_BYTES = 32; // 3*f32 pos + 3*f32 scale + 4*u8 rgba + 4*u8 rot
    if (file_size == 0 || (file_size % SPLAT_RECORD_BYTES) != 0) {
        get_logger()->error("Invalid .splat file size ({} bytes): {}", file_size, source_path.string());
        return false;
    }

    const uint    splat_count = static_cast<uint>(file_size / SPLAT_RECORD_BYTES);
    Vector<ubyte> raw(file_size);
    if (!file.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(file_size))) {
        return false;
    }

    constexpr float INV_SH_C0 = 1.0f / 0.28209479177387814f;

    out_asset.splats.resize(splat_count);
    out_asset.sh_rest.clear();
    out_asset.sh_degree = 0;
    out_asset.bounds    = Bounds3D();

    for (uint i = 0; i < splat_count; ++i) {
        const ubyte* ptr = raw.data() + static_cast<usize>(i) * SPLAT_RECORD_BYTES;
        Vector3      pos, scale;
        std::memcpy(&pos, ptr, 12);
        std::memcpy(&scale, ptr + 12, 12);

        const float r       = static_cast<float>(ptr[24]) / 255.0f;
        const float g       = static_cast<float>(ptr[25]) / 255.0f;
        const float b       = static_cast<float>(ptr[26]) / 255.0f;
        const float opacity = static_cast<float>(ptr[27]) / 255.0f;

        // Convert sRGB color [0,1] to SH0 DC coefficient
        const Vector3 sh0 = (Vector3(r, g, b) - Vector3(0.5f)) * INV_SH_C0;

        // .splat stores quat (w, x, y, z) quantized as uint8 (val - 128) / 128
        Vector4 quat(
            (static_cast<float>(ptr[29]) - 128.0f) / 128.0f,
            (static_cast<float>(ptr[30]) - 128.0f) / 128.0f,
            (static_cast<float>(ptr[31]) - 128.0f) / 128.0f,
            (static_cast<float>(ptr[28]) - 128.0f) / 128.0f);
        const float len = glm::length(quat);
        quat            = (len > 1e-6f) ? (quat / len) : Vector4(0.0f, 0.0f, 0.0f, 1.0f);

        const float radius = compute_3sigma_radius(scale);

        GPUGaussianSplat& dst = out_asset.splats[i];
        dst.position_radius   = Vector4(pos, radius);
        dst.scale_opacity     = Vector4(scale, opacity);
        dst.rotation          = quat;
        dst.sh0_flags         = Vector4(sh0, 0.0f);

        out_asset.bounds.expand(pos - Vector3(radius));
        out_asset.bounds.expand(pos + Vector3(radius));
    }

    return true;
}

static bool cook_gaussian_splat(OSPath source_path, OSPath caches_root, nlohmann::json& metadata, bool is_ply)
{
    if (!source_path || !caches_root) {
        return false;
    }

    GaussianSplatAsset asset;
    const Path         src(source_path);
    const bool         ok = is_ply ? parse_ply_file(src, asset) : parse_splat_file(src, asset);
    if (!ok) {
        return false;
    }

    const AssetID guid       = metadata["guid"].get<AssetID>();
    const String  rel_path   = "gsplats/" + std::to_string(guid) + ".gsplat";
    const Path    cache_path = Path(caches_root) / rel_path;

    if (!GaussianSplatAsset::saver().save(&asset, cache_path.c_str())) {
        return false;
    }

    metadata["path"] = rel_path;
    return true;
}

static void configure_gsplat(const AssetConfigContext&)
{
}

static bool process_ply(JSON& metadata, OSPath source_path, OSPath caches_root)
{
    return cook_gaussian_splat(source_path, caches_root, metadata, true);
}

static bool process_splat(JSON& metadata, OSPath source_path, OSPath caches_root)
{
    return cook_gaussian_splat(source_path, caches_root, metadata, false);
}

static uint get_ply_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".ply";
    }
    return 1;
}

static uint get_splat_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".splat";
    }
    return 1;
}

namespace lyra::gsplat::ply::cooker
{
    void prepare()
    {
    }

    void cleanup()
    {
    }

    AssetCookerAPI create()
    {
        auto api                     = AssetCookerAPI{};
        api.configure                = configure_gsplat;
        api.process                  = process_ply;
        api.get_supported_extensions = get_ply_extensions;
        return api;
    }
} // namespace lyra::gsplat::ply::cooker

namespace lyra::gsplat::splat::cooker
{
    void prepare()
    {
    }

    void cleanup()
    {
    }

    AssetCookerAPI create()
    {
        auto api                     = AssetCookerAPI{};
        api.configure                = configure_gsplat;
        api.process                  = process_splat;
        api.get_supported_extensions = get_splat_extensions;
        return api;
    }
} // namespace lyra::gsplat::splat::cooker
