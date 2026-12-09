#pragma once
#include <cstdint>
#include "resolution_table.h"
#include <string>
#include <vector>

namespace sacred {
class Memory;
// Opt-in screen size other than the original 1024x768: Settings.cfg keys HD_WIDTH and HD_HEIGHT (both required,
// at least 1024x720). Without them the mode is off and every resolution cell keeps its original value.
struct ResolutionConfig {
    bool enabled = false;
    int32_t width = 1024, height = 768;
};
constexpr int32_t resolution_min_width = 1024, resolution_min_height = 720;
// Reads the keys from a Settings.cfg text ("KEY : value" lines). Values below the minimum are raised to it.
ResolutionConfig parse_resolution_settings(const std::string& text);
ResolutionConfig read_resolution_settings(const std::string& settings_path);
// The mode for a whole host display (fullscreen without explicit keys): its size raised to the minimum, off when that
// is the original 1024x768. A display lower than 768 gets the frame of its aspect that is 768 high (1280x720 ->
// 1366x768), which the presentation scales down, so the 1024x768 screens fit whole.
ResolutionConfig display_resolution(int width, int height);
// Opt-in HD rendering options, all off by default (Settings.cfg keys, then the environment, which wins):
//   RENDER_SCALE : k   / SACRED_RENDER_SCALE=k    internal render scale, integer 1..4 (others are ignored with a
//                                                 note; the previous value, Settings.cfg's or 1, stays)
//   TEXTURE_PACK : dir / SACRED_TEXTURE_PACK=dir  replacement textures by content hash (runtime/ddraw/texture_pack.h)
//   SACRED_TEXTURE_DUMP=dir                       writes every distinct texture content once as PNG
//   MENU_BACKGROUNDS : dir / SACRED_MENU_BACKGROUNDS=dir   wide images for the 1024x768 screens in HD mode
//                                                 (runtime/ddraw/menu_backdrops.h)
//   HIDPI : 0 / SACRED_HIDPI=0                    macOS: keeps the window's drawable in points (see hidpi_drawable)
struct HdOptions {
    uint32_t render_scale = 1;
    uint32_t texture_upscale = 0; // TEXTURE_UPSCALE / SACRED_TEXTURE_UPSCALE: 2..4 (0 or 1: off)
    bool hidpi = true;            // HIDPI / SACRED_HIDPI: 0 or 1 (others are ignored with a note)
    std::string texture_pack, texture_dump, menu_backgrounds;
    std::vector<std::string> notes; // one line per ignored value, for the log
};
// The directories (TEXTURE_PACK, MENU_BACKGROUNDS, from Settings.cfg or the environment) go through option_directory.
HdOptions parse_hd_options(const std::string& settings_text, const char* env_scale, const char* env_pack,
                           const char* env_dump, const char* env_backgrounds = nullptr, const char* home = nullptr,
                           const char* env_hidpi = nullptr);
// macOS: whether the game window asks for a drawable in the display's pixels (SDL_WINDOW_ALLOW_HIGHDPI). Only a
// render scale of 2 or more has the pixels to fill one; at scale 1 the window stays as it always was. On a display
// in a HiDPI mode the 2x frame then reaches the panel about 1:1 instead of being filtered down to the window's
// points and stretched again by the system.
bool hidpi_drawable(const HdOptions& options);
// A directory value as written by hand: surrounding blanks trimmed, one pair of surrounding quotes ("..." or '...')
// removed, and a leading "~/" (or a lone "~") replaced by `home` ($HOME) when that is set.
std::string option_directory(const std::string& value, const char* home);
HdOptions read_hd_options(const std::string& settings_path);
// SACRED_TEXTURE_CACHE_MB: decoded replacements kept in memory, integer 1..65536 MB; unset gives 128, anything
// else gives 128 and sets *note.
size_t parse_texture_cache_mb(const char* value, std::string* note);
// Frame rate limit (Settings.cfg FPS_LIMIT, then SACRED_FPS_LIMIT, which wins): an integer 30..240 or `auto` (the
// display's refresh rate, clamped to that range). Unset, 60 or an invalid value (with a note) keep the original 60.
// The game's own limiter, the frame-counted timeouts of the generated table (F) and the vertical-blank clock follow it.
constexpr int32_t fps_limit_default = 60, fps_limit_min = 30, fps_limit_max = 240;
struct FpsLimit {
    int32_t fps = fps_limit_default;
    bool automatic = false;         // `auto`: fps is filled in from the display (resolve_fps_limit)
    std::vector<std::string> notes; // one line per ignored value, for the log
};
FpsLimit parse_fps_limit(const std::string& settings_text, const char* env_limit);
FpsLimit read_fps_limit(const std::string& settings_path);
// True when Settings.cfg names WAITRETRACE. Without it the game waits for one vertical blank per flip (its
// default 1); the port's default is 0 (see DirectDraw::frame_vblank_default_off).
bool has_wait_retrace(const std::string& settings_path);
// The value of a Settings.cfg key (its last line, trimmed), "" when absent or when the file cannot be read.
std::string read_setting(const std::string& settings_path, const std::string& key);
// Settings.cfg keys the port depends on, held at 1 whatever the file says: GFX32 (without it the texture loader asks
// for a 16 bpp display mode, which the DirectDraw runtime does not offer, and the driver set-up reads a null mode)
// and COMPAT_VIDEO (films are blitted over the window rectangle; the other path draws them as a fixed 1024x768 quad,
// which an HD screen shows in its top-left corner). The GOG English 2.28 installation has neither key.
struct ForcedSetting {
    std::string key, was; // was: the previous value, "missing" when the file had no such line
};
// Sets every line of those keys to "KEY : 1" and appends the missing ones with the file's own line ending (CR LF when
// it has none); every other line stays as it was. Returns what changed (empty: the text is untouched).
std::vector<ForcedSetting> force_required_settings(std::string& text);
// The same on a file, rewritten (through a temporary file renamed over it) only when something changed. False when
// the file cannot be read or written.
bool force_required_settings_file(const std::string& settings_path, std::vector<ForcedSetting>& changed);
// DISPLAY : n in Settings.cfg: the host display to run on, 1-based; 0 (also when absent, `auto` or invalid) picks
// the display under the pointer at start-up.
int parse_display_setting(const std::string& settings_text);
int read_display_setting(const std::string& settings_path);
// The limit for a display refreshing at `refresh_hz` (0: unknown, then 60) when automatic, clamped to 30..240.
int32_t resolve_fps_limit(const FpsLimit& limit, int refresh_hz);
// Writes the generated table into the mapped image: code cells always (original values when off), data sites only
// when the mode is on. Returns the number of guest writes.
unsigned apply_resolution(Memory& memory, const ResolutionConfig& config, int32_t fps = fps_limit_default);
// Rewrites only the cells that depend on the frame rate limit (safe while the game runs). Returns the writes.
unsigned apply_fps_limit(Memory& memory, const ResolutionConfig& config, int32_t fps);
// Settings.cfg switches of the generated table (e.g. LEGACY_UI : 1, the original Sacred UI skin, menu art and music
// instead of the Underworld ones): any value but 0 turns one on. Returns the settings that are on.
std::vector<std::string> parse_option_settings(const std::string& text);
// Writes every switch's guest word (1 when on, 0 otherwise); returns the settings that are on.
std::vector<std::string> apply_options(Memory& memory, const std::string& settings_path);
// Guest word that hooks raise while a screen designed for 1024x768 draws (0 when the table has none). The present
// that finds it raised shows that screen centred and clears it; see DirectDraw::inset_word.
uint32_t resolution_inset_word();
// The generated table the functions above read (the game module's, or a test fixture); set before any of them runs.
void use_resolution_table(const struct ::ResolutionTable& table);
}
