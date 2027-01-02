#include "Tools/font_packer.hpp"
#include "Assets/FileFormatting/FontFormat/headers.hpp"

#include <msdf-atlas-gen/msdf-atlas-gen.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace WesternRaccoon::Assets::FileFormatting::FontFormat;

namespace WesternRaccoon::Tools::FontPacker
{

    namespace
    {

        bool parse_uint32(std::string_view sv, uint32_t &out)
        {
            if (sv.empty())
            {
                return false;
            }
            const char *begin = sv.data();
            const char *end = sv.data() + sv.size();
            auto [ptr, ec] = std::from_chars(begin, end, out, 10);
            return ec == std::errc{} && ptr == end;
        }

        msdf_atlas::Charset build_default_charset()
        {
            msdf_atlas::Charset charset;
            // Basic ASCII printable characters
            for (uint32_t cp = 0x0020; cp <= 0x007E; ++cp)
            {
                charset.add(cp);
            }
            // Cyrillic block (Russian + extended Cyrillic)
            for (uint32_t cp = 0x0400; cp <= 0x04FF; ++cp)
            {
                charset.add(cp);
            }
            return charset;
        }

    } // namespace

    bool parse_font_filename(const fs::path &file_path, FontJob &out_job)
    {
        std::string ext = file_path.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c)
                       { return static_cast<char>(std::tolower(c)); });
        if (ext != ".ttf")
        {
            return false;
        }

        std::string stem = file_path.stem().string();

        size_t first_sep = stem.find('_');
        if (first_sep == std::string::npos)
        {
            return false;
        }

        size_t second_sep = stem.find('_', first_sep + 1);
        if (second_sep == std::string::npos)
        {
            return false;
        }

        std::string_view font_id_str(stem.data(), first_sep);
        std::string_view tex_id_str(stem.data() + first_sep + 1, second_sep - (first_sep + 1));
        std::string_view custom_name(stem.data() + second_sep + 1, stem.size() - (second_sep + 1));

        if (custom_name.empty())
        {
            return false;
        }

        uint32_t font_uuid = 0;
        uint32_t texture_uuid = 0;
        if (!parse_uint32(font_id_str, font_uuid) || !parse_uint32(tex_id_str, texture_uuid))
        {
            return false;
        }

        out_job.source_path = file_path;
        out_job.font_uuid = font_uuid;
        out_job.texture_uuid = texture_uuid;
        return true;
    }

    bool pack_single_font(
        msdfgen::FreetypeHandle *ft,
        const FontJob &job,
        const FontPackOptions &opts)
    {
        std::string font_path_str = job.source_path.string();
        msdfgen::FontHandle *font = msdfgen::loadFont(ft, font_path_str.c_str());
        if (!font)
        {
            std::cerr << "[Error] FreeType failed to load font: " << job.source_path << "\n";
            return false;
        }

        const msdf_atlas::Charset charset = build_default_charset();
        std::vector<msdf_atlas::GlyphGeometry> glyphs;
        msdf_atlas::FontGeometry font_geometry(&glyphs);

        int glyphs_loaded = font_geometry.loadCharset(font, 1.0, charset);
        if (glyphs_loaded <= 0 || glyphs.empty())
        {
            std::cerr << "[Error] No glyphs loaded from font: " << job.source_path << "\n";
            msdfgen::destroyFont(font);
            return false;
        }

        constexpr double max_corner_angle = 3.0;
        for (msdf_atlas::GlyphGeometry &glyph : glyphs)
        {
            glyph.edgeColoring(&msdfgen::edgeColoringInkTrap, max_corner_angle, 0);
        }

        const int atlas_w = opts.atlas_size;
        const int atlas_h = opts.atlas_size;

        msdf_atlas::TightAtlasPacker packer;
        packer.setDimensions(atlas_w, atlas_h);
        packer.setPixelRange(PIXEL_RANGE);
        packer.setMiterLimit(1.0);

        if (int remaining = packer.pack(glyphs.data(), static_cast<int>(glyphs.size())); remaining != 0)
        {
            std::cerr << "[Error] Failed to pack all glyphs into " << atlas_w << "x" << atlas_h
                      << " atlas for: " << job.source_path << "\n";
            msdfgen::destroyFont(font);
            return false;
        }

        const double em_scale_px = packer.getScale();
        if (em_scale_px <= 0.0)
        {
            std::cerr << "[Error] Invalid packer scale computed for: " << job.source_path << "\n";
            msdfgen::destroyFont(font);
            return false;
        }

        using GeneratorType = msdf_atlas::ImmediateAtlasGenerator<
            float,
            3,
            msdf_atlas::msdfGenerator,
            msdf_atlas::BitmapAtlasStorage<msdf_atlas::byte, 3>>;

        const unsigned int thread_count = std::max(1u, std::thread::hardware_concurrency());
        GeneratorType generator(atlas_w, atlas_h);
        msdf_atlas::GeneratorAttributes attributes;
        attributes.config.overlapSupport = true;
        attributes.scanlinePass = true;
        generator.setAttributes(attributes);
        generator.setThreadCount(static_cast<int>(thread_count));
        generator.generate(glyphs.data(), static_cast<int>(glyphs.size()));

        fs::path out_png = opts.out_texture_dir / (std::to_string(job.texture_uuid) + ".png");
        if (!msdfgen::savePng(generator.atlasStorage(), out_png.string().c_str()))
        {
            std::cerr << "[Error] Failed to write PNG texture: " << out_png << "\n";
            msdfgen::destroyFont(font);
            return false;
        }

        std::vector<GlyphRect> rects;
        rects.reserve(glyphs.size());

        const double inv_w = 1.0 / static_cast<double>(atlas_w);
        const double inv_h = 1.0 / static_cast<double>(atlas_h);

        for (const msdf_atlas::GlyphGeometry &g : glyphs)
        {
            double pl = 0.0, pb = 0.0, pr = 0.0, pt = 0.0;
            double al = 0.0, ab = 0.0, ar = 0.0, at = 0.0;
            g.getQuadPlaneBounds(pl, pb, pr, pt);
            g.getQuadAtlasBounds(al, ab, ar, at);

            GlyphRect rect{};
            rect.code = g.getCodepoint();
            rect.advance = static_cast<float>(g.getAdvance());

            rect.start[0] = static_cast<float>(al * inv_w);
            rect.start[1] = static_cast<float>(1.0 - at * inv_h);
            rect.end[0] = static_cast<float>(ar * inv_w);
            rect.end[1] = static_cast<float>(1.0 - ab * inv_h);

            const double cursor_px_x = al - pl * em_scale_px;
            const double cursor_px_y = at - pt * em_scale_px;

            rect.pivot[0] = static_cast<float>(cursor_px_x * inv_w);
            rect.pivot[1] = static_cast<float>(1.0 - cursor_px_y * inv_h);

            rects.push_back(rect);
        }

        std::sort(rects.begin(), rects.end(), [](const GlyphRect &a, const GlyphRect &b)
                  { return a.code < b.code; });

        std::vector<AdvanceAdjust> adjusts;
        const auto &kerning_map = font_geometry.getKerning();
        adjusts.reserve(kerning_map.size());

        for (const auto &[index_pair, kern_em] : kerning_map)
        {
            AdvanceAdjust adj{};
            adj.left = glyphs[index_pair.first].getCodepoint();
            adj.right = glyphs[index_pair.second].getCodepoint();
            adj.em_delta = static_cast<float>(kern_em);
            adjusts.push_back(adj);
        }

        std::sort(adjusts.begin(), adjusts.end(), [](const AdvanceAdjust &a, const AdvanceAdjust &b)
                  {
        if (a.left != b.left) {
            return a.left < b.left;
        }
        return a.right < b.right; });

        const auto &metrics = font_geometry.getMetrics();
        FontBinaryHeader header{};
        header.texture_uuid = job.texture_uuid;
        header.adjust_count = static_cast<uint32_t>(adjusts.size());
        header.glyph_count = static_cast<uint32_t>(rects.size());
        header.em_to_uv = static_cast<float>(em_scale_px * inv_w);
        header.line_height = static_cast<float>(metrics.lineHeight);
        header.px_range = static_cast<float>(PIXEL_RANGE);

        fs::path out_fntb = opts.out_font_dir / (std::to_string(job.font_uuid) + ".fntb");
        std::ofstream out_stream(out_fntb, std::ios::binary | std::ios::trunc);
        if (!out_stream.is_open())
        {
            std::cerr << "[Error] Failed to open output font file: " << out_fntb << "\n";
            msdfgen::destroyFont(font);
            return false;
        }

        out_stream.write(reinterpret_cast<const char *>(&header), sizeof(header));
        if (!adjusts.empty())
        {
            out_stream.write(reinterpret_cast<const char *>(adjusts.data()),
                             static_cast<std::streamsize>(adjusts.size() * sizeof(AdvanceAdjust)));
        }
        if (!rects.empty())
        {
            out_stream.write(reinterpret_cast<const char *>(rects.data()),
                             static_cast<std::streamsize>(rects.size() * sizeof(GlyphRect)));
        }

        if (!out_stream.good())
        {
            std::cerr << "[Error] I/O error while writing: " << out_fntb << "\n";
            msdfgen::destroyFont(font);
            return false;
        }

        msdfgen::destroyFont(font);
        return true;
    }

} // namespace WesternRaccoon::Tools::FontPacker
