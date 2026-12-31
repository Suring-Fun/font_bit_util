#include "FontBinaryFormat.hpp"

#include <msdf-atlas-gen/msdf-atlas-gen.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

using namespace WesternRaccoon::FileFormatting;

namespace fs = std::filesystem;

namespace {

constexpr int    DEFAULT_ATLAS_SIZE = 512;
constexpr double PIXEL_RANGE        = 4.0;

struct CliArgs {
    fs::path in_dir;
    fs::path out_texture_dir;
    fs::path out_font_dir;
    int      atlas_size = DEFAULT_ATLAS_SIZE;
};

struct FontJob {
    fs::path source_path;
    uint32_t font_uuid    = 0;
    uint32_t texture_uuid = 0;
};

bool parse_uint32(std::string_view sv, uint32_t& out) {
    if (sv.empty()) {
        return false;
    }
    const char* begin = sv.data();
    const char* end   = sv.data() + sv.size();
    auto [ptr, ec]    = std::from_chars(begin, end, out, 10);
    return ec == std::errc{} && ptr == end;
}

bool parse_cli(int argc, char** argv, CliArgs& args) {
    bool has_in   = false;
    bool has_tex  = false;
    bool has_font = false;

    for (int i = 1; i < argc; ++i) {
        std::string_view flag(argv[i]);
        if (flag == "-in-dir" && i + 1 < argc) {
            args.in_dir = argv[++i];
            has_in      = true;
        } else if (flag == "-out-texture-dir" && i + 1 < argc) {
            args.out_texture_dir = argv[++i];
            has_tex              = true;
        } else if (flag == "-out-font-dir" && i + 1 < argc) {
            args.out_font_dir = argv[++i];
            has_font          = true;
        } else if (flag == "-atlas-size" && i + 1 < argc) {
            uint32_t parsed_size = 0;
            if (!parse_uint32(argv[++i], parsed_size) || parsed_size < 64 || parsed_size > 8192) {
                std::cerr << "[Error] Invalid -atlas-size value (expected integer between 64 and 8192).\n";
                return false;
            }
            args.atlas_size = static_cast<int>(parsed_size);
        } else {
            std::cerr << "[Error] Unknown or incomplete argument: " << flag << "\n";
            return false;
        }
    }

    if (!has_in || !has_tex || !has_font) {
        std::cerr << "Usage: font_bit_util -in-dir <dir> -out-texture-dir <dir> -out-font-dir <dir> [-atlas-size <px>]\n";
        return false;
    }

    return true;
}

// Validates and parses "<uuid>_<texture_uuid>_<custom-name>.ttf"
bool parse_font_filename(const fs::path& file_path, FontJob& out_job) {
    std::string stem = file_path.stem().string();

    size_t first_sep = stem.find('_');
    if (first_sep == std::string::npos) {
        return false;
    }

    size_t second_sep = stem.find('_', first_sep + 1);
    if (second_sep == std::string::npos) {
        return false;
    }

    std::string_view font_id_str(stem.data(), first_sep);
    std::string_view tex_id_str(stem.data() + first_sep + 1, second_sep - (first_sep + 1));
    std::string_view custom_name(stem.data() + second_sep + 1, stem.size() - (second_sep + 1));

    if (custom_name.empty()) {
        return false;
    }

    uint32_t font_uuid    = 0;
    uint32_t texture_uuid = 0;
    if (!parse_uint32(font_id_str, font_uuid) || !parse_uint32(tex_id_str, texture_uuid)) {
        return false;
    }

    out_job.source_path  = file_path;
    out_job.font_uuid    = font_uuid;
    out_job.texture_uuid = texture_uuid;
    return true;
}

// Pre-flight validation pass across the entire input directory tree
bool discover_and_validate_jobs(const fs::path& in_dir, std::vector<FontJob>& out_jobs) {
    std::error_code ec;
    if (!fs::exists(in_dir, ec) || !fs::is_directory(in_dir, ec)) {
        std::cerr << "[Error] Input directory does not exist: " << in_dir << "\n";
        return false;
    }

    std::unordered_set<uint32_t> seen_font_uuids;
    std::unordered_set<uint32_t> seen_texture_uuids;

    for (const auto& entry : fs::recursive_directory_iterator(in_dir, ec)) {
        if (ec) {
            std::cerr << "[Error] Failed while scanning directory: " << ec.message() << "\n";
            return false;
        }
        if (!entry.is_regular_file(ec)) {
            continue;
        }

        // Check extension case-insensitively for .ttf
        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (ext != ".ttf") {
            continue;
        }

        FontJob job;
        if (!parse_font_filename(entry.path(), job)) {
            std::cerr << "[Error] Filename template mismatch (expected <uuid>_<texture_uuid>_<custom-name>.ttf): "
                      << entry.path() << "\n";
            return false;
        }

        if (!seen_font_uuids.insert(job.font_uuid).second) {
            std::cerr << "[Error] Duplicate font <uuid> (" << job.font_uuid << ") in: " << entry.path() << "\n";
            return false;
        }

        if (!seen_texture_uuids.insert(job.texture_uuid).second) {
            std::cerr << "[Error] Duplicate <texture_uuid> (" << job.texture_uuid << ") in: " << entry.path() << "\n";
            return false;
        }

        out_jobs.push_back(std::move(job));
    }

    return true;
}

msdf_atlas::Charset build_default_charset() {
    msdf_atlas::Charset charset;
    // Basic ASCII printable characters
    for (uint32_t cp = 0x0020; cp <= 0x007E; ++cp) {
        charset.add(cp);
    }
    // Cyrillic block (Russian + extended Cyrillic)
    for (uint32_t cp = 0x0400; cp <= 0x04FF; ++cp) {
        charset.add(cp);
    }
    return charset;
}

bool process_font_job(
    msdfgen::FreetypeHandle* ft,
    const FontJob& job,
    const CliArgs& args,
    const msdf_atlas::Charset& charset,
    unsigned int thread_count)
{
    std::string font_path_str = job.source_path.string();
    msdfgen::FontHandle* font = msdfgen::loadFont(ft, font_path_str.c_str());
    if (!font) {
        std::cerr << "[Error] FreeType failed to load font: " << job.source_path << "\n";
        return false;
    }

    std::vector<msdf_atlas::GlyphGeometry> glyphs;
    msdf_atlas::FontGeometry font_geometry(&glyphs);

    // Load glyph geometries in normalized em units (scale = 1.0)
    int glyphs_loaded = font_geometry.loadCharset(font, 1.0, charset);
    if (glyphs_loaded <= 0 || glyphs.empty()) {
        std::cerr << "[Error] No glyphs loaded from font: " << job.source_path << "\n";
        msdfgen::destroyFont(font);
        return false;
    }

    // Assign multi-channel edge colors to preserve sharp corners
    constexpr double max_corner_angle = 3.0; // radians (~171 degrees)
    for (msdf_atlas::GlyphGeometry& glyph : glyphs) {
        glyph.edgeColoring(&msdfgen::edgeColoringInkTrap, max_corner_angle, 0);
    }

    const int atlas_w = args.atlas_size;
    const int atlas_h = args.atlas_size;

    // Pack all glyphs into a fixed square atlas of size atlas_size x atlas_size
    msdf_atlas::TightAtlasPacker packer;
    packer.setDimensions(atlas_w, atlas_h);
    packer.setPixelRange(PIXEL_RANGE);
    packer.setMiterLimit(1.0);

    if (int remaining = packer.pack(glyphs.data(), static_cast<int>(glyphs.size())); remaining != 0) {
        std::cerr << "[Error] Failed to pack all glyphs into " << atlas_w << "x" << atlas_h
                  << " atlas for: " << job.source_path << "\n";
        msdfgen::destroyFont(font);
        return false;
    }

    const double em_scale_px = packer.getScale(); // Pixels per 1.0 em in the atlas
    if (em_scale_px <= 0.0) {
        std::cerr << "[Error] Invalid packer scale computed for: " << job.source_path << "\n";
        msdfgen::destroyFont(font);
        return false;
    }

    // Generate 3-channel MSDF bitmap on CPU
    using GeneratorType = msdf_atlas::ImmediateAtlasGenerator<
        float,
        3,
        msdf_atlas::msdfGenerator,
        msdf_atlas::BitmapAtlasStorage<msdf_atlas::byte, 3>
    >;

    GeneratorType generator(atlas_w, atlas_h);
    msdf_atlas::GeneratorAttributes attributes;
    attributes.config.overlapSupport = true;
    attributes.scanlinePass          = true;
    generator.setAttributes(attributes);
    generator.setThreadCount(static_cast<int>(thread_count));
    generator.generate(glyphs.data(), static_cast<int>(glyphs.size()));

    // Save PNG texture to <out-texture-dir>/<texture_uuid>.png
    fs::path out_png = args.out_texture_dir / (std::to_string(job.texture_uuid) + ".png");
    if (!msdfgen::savePng(generator.atlasStorage(), out_png.string().c_str())) {
        std::cerr << "[Error] Failed to write PNG texture: " << out_png << "\n";
        msdfgen::destroyFont(font);
        return false;
    }

    // Build sorted GlyphRect array
    std::vector<GlyphRect> rects;
    rects.reserve(glyphs.size());

    const double inv_w = 1.0 / static_cast<double>(atlas_w);
    const double inv_h = 1.0 / static_cast<double>(atlas_h);

    for (const msdf_atlas::GlyphGeometry& g : glyphs) {
        double pl = 0.0, pb = 0.0, pr = 0.0, pt = 0.0; // Plane bounds in em (Y-up)
        double al = 0.0, ab = 0.0, ar = 0.0, at = 0.0; // Atlas bounds in pixels (Y-up)
        g.getQuadPlaneBounds(pl, pb, pr, pt);
        g.getQuadAtlasBounds(al, ab, ar, at);

        GlyphRect rect{};
        rect.code    = g.getCodepoint();
        rect.advance = static_cast<float>(g.getAdvance());

        // Convert atlas pixel coordinates to top-left origin UV space [0.0, 1.0]
        rect.start[0] = static_cast<float>(al * inv_w);
        rect.start[1] = static_cast<float>(1.0 - at * inv_h);
        rect.end[0]   = static_cast<float>(ar * inv_w);
        rect.end[1]   = static_cast<float>(1.0 - ab * inv_h);

        // Compute baseline cursor origin (pivot) in the same top-left atlas UV space.
        // Note: pl is offset from baseline cursor to left edge in em;
        // pt is offset from baseline cursor to top edge in em (Y-up).
        const double cursor_px_x = al - pl * em_scale_px;
        const double cursor_px_y = at - pt * em_scale_px; // Y-up pixel coordinate of baseline

        rect.pivot[0] = static_cast<float>(cursor_px_x * inv_w);
        rect.pivot[1] = static_cast<float>(1.0 - cursor_px_y * inv_h);

        rects.push_back(rect);
    }

    std::sort(rects.begin(), rects.end(), [](const GlyphRect& a, const GlyphRect& b) {
        return a.code < b.code;
    });

    // Build sorted AdvanceAdjust (kerning) array
    std::vector<AdvanceAdjust> adjusts;
    const auto& kerning_map = font_geometry.getKerning();
    adjusts.reserve(kerning_map.size());

    for (const auto& [index_pair, kern_em] : kerning_map) {
        AdvanceAdjust adj{};
        adj.left     = glyphs[index_pair.first].getCodepoint();
        adj.right    = glyphs[index_pair.second].getCodepoint();
        adj.em_delta = static_cast<float>(kern_em);
        adjusts.push_back(adj);
    }

    std::sort(adjusts.begin(), adjusts.end(), [](const AdvanceAdjust& a, const AdvanceAdjust& b) {
        if (a.left != b.left) {
            return a.left < b.left;
        }
        return a.right < b.right;
    });

    // Prepare binary header
    const auto& metrics = font_geometry.getMetrics();
    FontBinaryHeader header{};
    header.texture_uuid = job.texture_uuid;
    header.adjust_count = static_cast<uint32_t>(adjusts.size());
    header.glyph_count  = static_cast<uint32_t>(rects.size());
    header.em_to_uv     = static_cast<float>(em_scale_px * inv_w);
    header.line_height  = static_cast<float>(metrics.lineHeight);
    header.px_range     = static_cast<float>(PIXEL_RANGE);

    // Write <out-font-dir>/<uuid>.fntb
    fs::path out_fntb = args.out_font_dir / (std::to_string(job.font_uuid) + ".fntb");
    std::ofstream out_stream(out_fntb, std::ios::binary | std::ios::trunc);
    if (!out_stream.is_open()) {
        std::cerr << "[Error] Failed to open output font file: " << out_fntb << "\n";
        msdfgen::destroyFont(font);
        return false;
    }

    out_stream.write(reinterpret_cast<const char*>(&header), sizeof(header));
    if (!adjusts.empty()) {
        out_stream.write(reinterpret_cast<const char*>(adjusts.data()),
                         static_cast<std::streamsize>(adjusts.size() * sizeof(AdvanceAdjust)));
    }
    if (!rects.empty()) {
        out_stream.write(reinterpret_cast<const char*>(rects.data()),
                         static_cast<std::streamsize>(rects.size() * sizeof(GlyphRect)));
    }

    if (!out_stream.good()) {
        std::cerr << "[Error] I/O error while writing: " << out_fntb << "\n";
        msdfgen::destroyFont(font);
        return false;
    }

    msdfgen::destroyFont(font);
    return true;
}

} // namespace

int main(int argc, char** argv) {
    CliArgs args;
    if (!parse_cli(argc, argv, args)) {
        return 1;
    }

    std::vector<FontJob> jobs;
    if (!discover_and_validate_jobs(args.in_dir, jobs)) {
        return 1;
    }

    std::error_code ec;
    fs::create_directories(args.out_texture_dir, ec);
    if (ec) {
        std::cerr << "[Error] Failed to create texture output directory: " << ec.message() << "\n";
        return 1;
    }

    fs::create_directories(args.out_font_dir, ec);
    if (ec) {
        std::cerr << "[Error] Failed to create font output directory: " << ec.message() << "\n";
        return 1;
    }

    if (jobs.empty()) {
        std::cout << "[font_bit_util] No .ttf files found in " << args.in_dir << "\n";
        return 0;
    }

    msdfgen::FreetypeHandle* ft = msdfgen::initializeFreetype();
    if (!ft) {
        std::cerr << "[Error] Failed to initialize FreeType.\n";
        return 1;
    }

    const msdf_atlas::Charset charset = build_default_charset();
    const unsigned int thread_count   = std::max(1u, std::thread::hardware_concurrency());

    for (const FontJob& job : jobs) {
        std::cout << "[font_bit_util] Packing font " << job.font_uuid
                  << " -> texture " << job.texture_uuid << ".png ("
                  << args.atlas_size << "x" << args.atlas_size << ") ...\n";

        if (!process_font_job(ft, job, args, charset, thread_count)) {
            msdfgen::deinitializeFreetype(ft);
            return 1;
        }
    }

    msdfgen::deinitializeFreetype(ft);
    std::cout << "[font_bit_util] Successfully processed " << jobs.size() << " font(s).\n";
    return 0;
}
