# `wr_font_bit_util`

**`wr_font_bit_util`** is a C++20 command-line asset compiler that converts FreeType vector fonts (`.ttf`) into Multi-channel Signed Distance Field (MSDF) texture atlases (`.png`) and compact, zero-copy binary font metadata files (`.fntb`).

Built on top of [msdf-atlas-gen](https://github.com/Chlumsky/msdf-atlas-gen), it is designed to be embedded directly into C++ game engines as a vendored build tool, sharing a single header (`FontBinaryFormat.hpp`) between the offline asset packer and the runtime renderer.

---

## Features

* **Sharp Corner Preservation:** Generates 3-channel MSDF atlases (`RGB`) that maintain crisp corners and smooth curves at any screen resolution or zoom level.
* **Zero-Copy Binary Format (`.fntb`):** Packed C structs with natural 4-byte alignment, ready for direct `mmap` or `fread` loading with no runtime text parsing.
* **O(log N) Runtime Lookups:** Pre-sorts glyph metrics and kerning pairs for instant binary search (`std::lower_bound`).
* **Build-System Friendly:** Performs fast pre-flight filename and UUID collision validation before processing, immediately returning a non-zero exit code on any error so CMake, Make, or Ninja can halt the build.
* **Built-in ASCII + Cyrillic Support:** Packs printable ASCII (`U+0020`–`U+007E`) and Cyrillic (`U+0400`–`U+04FF`) character sets out of the box.

---

## Directory Structure

```text
vendor/wr_font_bit_util/
├── CMakeLists.txt
├── LICENSE
├── README.md
├── include/
│   ├── format_opened/
│   │   └── Assets/
│   │       └── FileFormatting/
│   │           └── FontFormat/
│   │               └── headers.hpp   # Public binary layout & runtime helpers
│   └── Tools/
│       └── font_packer.hpp           # Font packer API & configuration structs
├── src/
│   ├── font_packer.cpp               # MSDF atlas generation & .fntb serialization
│   └── main.cpp                      # CLI11 entry point
└── vendor/
    ├── CLI11/                        # Git submodule (command-line parser)
    └── msdf-atlas-gen/               # Git submodule (with msdfgen & FreeType)
```

---

## Setup & Building

### 1. Cloning with Submodules
Initialize the vendored `msdf-atlas-gen` and `CLI11` dependencies recursively when cloning.

### 2. Standalone Build
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

### 3. Integrating into Your Engine's `CMakeLists.txt`
`wr_font_bit_util` exposes the CLI executable (`font_bit_util`), a header-only interface library (`font_bit_format`), and the `wr_add_font_export_target` CMake helper for incremental 1-to-1 builds:

```cmake
add_subdirectory(vendor/wr_font_bit_util)

# Expose Assets/FileFormatting/FontFormat/headers.hpp to your engine
target_link_libraries(YourEngine PRIVATE font_bit_format)

# Incrementally pack modified fonts during engine build
wr_add_font_export_target(
    TARGET ExportFonts
    SCAN_DIRS "${CMAKE_SOURCE_DIR}/assets/fonts"
    OUT_TEXTURE_DIR "${CMAKE_BINARY_DIR}/textures"
    OUT_FONT_DIR "${CMAKE_BINARY_DIR}/fonts"
    ATLAS_SIZE 512
)
add_dependencies(YourEngine ExportFonts)
```

---

## Usage

### Input Naming Convention
`wr_add_font_export_target` recursively scans `SCAN_DIRS` for `.ttf` files matching the naming template:

```text
<uuid>_<texture_uuid>_<custom-name>.ttf
```

* **`<uuid>`** (`uint32_t`): Unique identifier for the font metadata file (`<uuid>.fntb`).
* **`<texture_uuid>`** (`uint32_t`): Unique identifier for the generated atlas texture (`<texture_uuid>.png`).
* **`<custom-name>`**: Human-readable label for developers (ignored during compilation).
* **Non-Matching Files:** Any non-matching project files inside `SCAN_DIRS` (e.g., notes, license text files, `.sfd` source files) are skipped with a status/warning message instead of failing the build.

**Example:**
* Input: `assets/fonts/ui/1001_5001_RobotoRegular.ttf`
* Outputs:
  * `<out-font-dir>/1001.fntb`
  * `<out-texture-dir>/5001.png`

*(Note: Output directories are always flat—nested input folder structures are not replicated).*

### Command-Line Arguments (`font_bit_util`)

| Flag | Required | Default | Description |
| :--- | :---: | :---: | :--- |
| `-i, --input <path>` | Yes | — | Single input `.ttf` font file path. |
| `-t, --out-texture-dir <path>` | Yes | — | Destination directory for generated `<texture_uuid>.png`. |
| `-f, --out-font-dir <path>` | Yes | — | Destination directory for generated `<uuid>.fntb`. |
| `-s, --atlas-size <px>` | No | `512` | Width and height (in pixels) of the square atlas (`64`–`8192`). |

**Example CLI Invocation:**
```bash
./font_bit_util \
  --input ./assets/fonts/ui/1001_5001_RobotoRegular.ttf \
  --out-texture-dir ./build/textures \
  --out-font-dir ./build/fonts \
  --atlas-size 512
```

---

## Binary Format Specification (`.fntb`)

All structures use 1-byte packing (`#pragma pack(push, 1)`), Little-Endian byte order, and IEEE 754 32-bit floats.

### File Layout
```text
+-----------------------------------+

| FontBinaryHeader (24 bytes)       |
+-----------------------------------+

| AdvanceAdjust[adjust_count]       |  <- Sorted ascending by (left, right)
| (12 bytes per entry)              |
+-----------------------------------+

| GlyphRect[glyph_count]            |  <- Sorted ascending by code
| (32 bytes per entry)              |
+-----------------------------------+
```

### C++ Structures (`FontBinaryFormat.hpp`)

```cpp
struct FontBinaryHeader {
    uint32_t texture_uuid;   // Associated atlas texture ID (<texture_uuid>.png)
    uint32_t adjust_count;   // Number of kerning pairs
    uint32_t glyph_count;    // Number of glyph entries
    float    em_to_uv;       // Size of 1.0 em in normalized atlas UV space [0.0, 1.0]
    float    line_height;    // Recommended line height in em units
    float    px_range;       // MSDF pixel distance range (default: 4.0)
};

struct AdvanceAdjust {
    union {
        struct {
            uint32_t left;   // Left glyph UTF-32 codepoint
            uint32_t right;  // Right glyph UTF-32 codepoint
        };
        uint64_t pair_key;
    };
    float em_delta;          // Horizontal kerning adjustment in em units
};

struct GlyphRect {
    uint32_t code;           // UTF-32 codepoint
    float    start[2];       // Top-left UV in atlas [0.0, 1.0]
    float    end[2];         // Bottom-right UV in atlas [0.0, 1.0]
    float    pivot[2];       // Baseline cursor origin in atlas UV space
    float    advance;        // Horizontal cursor advance in em units
};
```

---

## Engine Integration & Rendering

### 1. Loading & Querying in C++
Include `FontBinaryFormat.hpp` and wrap your loaded byte buffer with `FontBinaryView`:

```cpp
#include "Assets/FileFormatting/FontFormat/headers.hpp"

using namespace WesternRaccoon::Assets::FileFormatting::FontFormat;

// Map loaded file bytes (zero allocations)
FontBinaryView font = FontBinaryView::from_bytes(file_buffer.data(), file_buffer.size());
if (!font.is_valid()) {
    // Handle invalid or truncated file
}

// Lay out a glyph at baseline (cursor_x, cursor_y) in Y-down screen pixels
if (const GlyphRect* glyph = font.find_glyph(codepoint)) {
    GlyphScreenQuad quad = font.compute_quad(*glyph, cursor_x, cursor_y, font_size_px);
    
    // Draw quad using quad.pos_min, quad.pos_max, quad.uv_min, quad.uv_max...
    
    cursor_x += font.advance_x(*glyph, next_codepoint, font_size_px);
}
```

### 2. Fragment Shader (MSDF Reconstruction)
Sample the RGB atlas using bilinear filtering and reconstruct sharp edges via the median of three channels:

```glsl
float median(float r, float g, float b) {
    return max(min(r, g), min(max(r, g), b));
}

void main() {
    vec3 msd = texture(u_FontAtlas, v_UV).rgb;
    float sd = median(msd.r, msd.g, msd.b);

    vec2 unitRange = vec2(u_PxRange) / vec2(textureSize(u_FontAtlas, 0));
    vec2 screenTexSize = vec2(1.0) / fwidth(v_UV);
    float screenPxRange = max(0.5 * dot(unitRange, screenTexSize), 1.0);

    float screenPxDistance = screenPxRange * (sd - 0.5);
    float alpha = clamp(screenPxDistance + 0.5, 0.0, 1.0);

    outColor = vec4(v_Color.rgb, v_Color.a * alpha);
}
```
