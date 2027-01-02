#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

static_assert(std::endian::native == std::endian::little, "font_bit_util requires a Little-Endian target architecture.");
static_assert(sizeof(float) == 4, "font_bit_util requires 32-bit IEEE 754 floats.");

#pragma pack(push, 1)

namespace WesternRaccoon::Assets::FileFormatting::FontFormat
{
    struct AdvanceAdjust
    {
        union
        {
            struct
            {
                uint32_t left;  // Unicode codepoint of the left glyph (UTF-32)
                uint32_t right; // Unicode codepoint of the right glyph (UTF-32)
            };
            uint64_t pair_key; // Combined key (in Little-Endian, right is high 32 bits)
        };
        float em_delta; // Horizontal advance adjustment in normalized em units
    };

    struct GlyphRect
    {
        uint32_t code;  // Unicode codepoint (UTF-32)
        float start[2]; // Top-left corner of the glyph rect in atlas UV space [0.0, 1.0]
        float end[2];   // Bottom-right corner of the glyph rect in atlas UV space [0.0, 1.0]
        float pivot[2]; // Baseline cursor origin in atlas UV space (may lie outside [0.0, 1.0])
        float advance;  // Horizontal cursor advance after rendering this glyph in em units
    };

    struct FontBinaryHeader
    {
        uint32_t texture_uuid; // Associated atlas texture ID (<texture_uuid>.png)
        uint32_t adjust_count; // Number of elements in the adjusts array
        uint32_t glyph_count;  // Number of elements in the rects array
        float em_to_uv;        // Scale factor: size of 1.0 em in normalized atlas UV space
        float line_height;     // Recommended line height in em units
        float px_range;        // MSDF distance field pixel range (for shader screenPxRange)
    };

#pragma pack(pop)

    static_assert(sizeof(AdvanceAdjust) == 12, "Unexpected padding in AdvanceAdjust.");
    static_assert(sizeof(GlyphRect) == 32, "Unexpected padding in GlyphRect.");
    static_assert(sizeof(FontBinaryHeader) == 24, "Unexpected padding in FontBinaryHeader.");

    // ============================================================================
    // Runtime Helper Types & Zero-Copy View
    // ============================================================================

    struct GlyphScreenQuad
    {
        float pos_min[2]; // Top-left screen position in pixels (Y-down)
        float pos_max[2]; // Bottom-right screen position in pixels (Y-down)
        float uv_min[2];  // Top-left atlas UV
        float uv_max[2];  // Bottom-right atlas UV
    };

    // Non-owning view over a memory-mapped or loaded .fntb buffer
    struct FontBinaryView
    {
        const FontBinaryHeader *header = nullptr;
        std::span<const AdvanceAdjust> adjusts{};
        std::span<const GlyphRect> rects{};

        [[nodiscard]] constexpr bool is_valid() const noexcept
        {
            return header != nullptr;
        }

        // Safely maps a raw byte buffer to the header and sorted spans.
        // Returns an invalid view (is_valid() == false) if the buffer is truncated or corrupted.
        [[nodiscard]] static inline FontBinaryView from_bytes(const void *data, size_t byte_size) noexcept
        {
            if (!data || byte_size < sizeof(FontBinaryHeader))
            {
                return {};
            }

            const auto *base = static_cast<const uint8_t *>(data);
            const auto *hdr = reinterpret_cast<const FontBinaryHeader *>(base);

            const size_t adjusts_offset = sizeof(FontBinaryHeader);
            const size_t adjusts_bytes = static_cast<size_t>(hdr->adjust_count) * sizeof(AdvanceAdjust);
            const size_t rects_offset = adjusts_offset + adjusts_bytes;
            const size_t rects_bytes = static_cast<size_t>(hdr->glyph_count) * sizeof(GlyphRect);
            const size_t total_required = rects_offset + rects_bytes;

            if (byte_size < total_required || hdr->em_to_uv <= 0.0f)
            {
                return {};
            }

            FontBinaryView view;
            view.header = hdr;
            view.adjusts = std::span<const AdvanceAdjust>(
                reinterpret_cast<const AdvanceAdjust *>(base + adjusts_offset),
                hdr->adjust_count);
            view.rects = std::span<const GlyphRect>(
                reinterpret_cast<const GlyphRect *>(base + rects_offset),
                hdr->glyph_count);
            return view;
        }

        // Computes the exact expected file size in bytes from a header
        [[nodiscard]] static constexpr size_t expected_byte_size(const FontBinaryHeader &hdr) noexcept
        {
            return sizeof(FontBinaryHeader) + static_cast<size_t>(hdr.adjust_count) * sizeof(AdvanceAdjust) + static_cast<size_t>(hdr.glyph_count) * sizeof(GlyphRect);
        }

        // O(log N) binary search for a glyph by UTF-32 codepoint.
        // Falls back to '?' (0x003F) or the first glyph if fallback_if_missing is true.
        [[nodiscard]] inline const GlyphRect *find_glyph(uint32_t codepoint, bool fallback_if_missing = true) const noexcept
        {
            if (rects.empty())
            {
                return nullptr;
            }

            auto it = std::lower_bound(
                rects.begin(),
                rects.end(),
                codepoint,
                [](const GlyphRect &g, uint32_t cp) noexcept
                {
                    return g.code < cp;
                });

            if (it != rects.end() && it->code == codepoint)
            {
                return &(*it);
            }

            if (!fallback_if_missing)
            {
                return nullptr;
            }

            // Try fallback to '?' (U+003F) if not already searching for it
            if (codepoint != 0x003F)
            {
                if (const GlyphRect *q = find_glyph(0x003F, false))
                {
                    return q;
                }
            }

            return &rects.front();
        }

        // O(log N) binary search for kerning adjustment between two adjacent UTF-32 codepoints.
        // Returns 0.0f if no kerning pair exists.
        [[nodiscard]] inline float get_kerning_em(uint32_t left_codepoint, uint32_t right_codepoint) const noexcept
        {
            if (adjusts.empty())
            {
                return 0.0f;
            }

            auto it = std::lower_bound(
                adjusts.begin(),
                adjusts.end(),
                std::pair<uint32_t, uint32_t>{left_codepoint, right_codepoint},
                [](const AdvanceAdjust &adj, const std::pair<uint32_t, uint32_t> &target) noexcept
                {
                    if (adj.left != target.first)
                    {
                        return adj.left < target.first;
                    }
                    return adj.right < target.second;
                });

            if (it != adjusts.end() && it->left == left_codepoint && it->right == right_codepoint)
            {
                return it->em_delta;
            }

            return 0.0f;
        }

        // Computes screen-space quad bounds and UVs for a glyph placed at baseline (cursor_x, cursor_y)
        // in a top-left Y-down screen coordinate system.
        [[nodiscard]] inline GlyphScreenQuad compute_quad(
            const GlyphRect &glyph,
            float cursor_x,
            float cursor_y,
            float font_size_px) const noexcept
        {
            const float uv_to_px = font_size_px / header->em_to_uv;

            GlyphScreenQuad quad{};
            quad.pos_min[0] = cursor_x + (glyph.start[0] - glyph.pivot[0]) * uv_to_px;
            quad.pos_min[1] = cursor_y + (glyph.start[1] - glyph.pivot[1]) * uv_to_px;
            quad.pos_max[0] = cursor_x + (glyph.end[0] - glyph.pivot[0]) * uv_to_px;
            quad.pos_max[1] = cursor_y + (glyph.end[1] - glyph.pivot[1]) * uv_to_px;

            quad.uv_min[0] = glyph.start[0];
            quad.uv_min[1] = glyph.start[1];
            quad.uv_max[0] = glyph.end[0];
            quad.uv_max[1] = glyph.end[1];
            return quad;
        }

        // Helper for advancing cursor X between two glyphs (including kerning)
        [[nodiscard]] inline float advance_x(const GlyphRect &current, uint32_t next_codepoint, float font_size_px) const noexcept
        {
            const float kern = (next_codepoint != 0) ? get_kerning_em(current.code, next_codepoint) : 0.0f;
            return (current.advance + kern) * font_size_px;
        }

        // Helper for advancing cursor Y on newline
        [[nodiscard]] inline float line_advance_y(float font_size_px) const noexcept
        {
            return header->line_height * font_size_px;
        }
    };
}