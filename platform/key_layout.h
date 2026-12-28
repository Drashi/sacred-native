#pragma once
#include <SDL.h>

namespace sacred {
// The game binds its hotkeys to characters of a Latin layout. Under a layout without Latin letters a printable key is
// identified by where it sits on the keyboard: under a Cyrillic layout the key right of U is still I. A Latin layout
// (AZERTY, QWERTZ) keeps its own letters.
struct UsKey {
    SDL_Scancode scancode;
    char plain, shifted; // plain is the key's SDL_Keycode as well
};
inline const UsKey* us_key(SDL_Scancode scancode) {
    static const UsKey punctuation[] = {{SDL_SCANCODE_MINUS, '-', '_'},       {SDL_SCANCODE_EQUALS, '=', '+'},
                                        {SDL_SCANCODE_LEFTBRACKET, '[', '{'}, {SDL_SCANCODE_RIGHTBRACKET, ']', '}'},
                                        {SDL_SCANCODE_BACKSLASH, '\\', '|'},  {SDL_SCANCODE_SEMICOLON, ';', ':'},
                                        {SDL_SCANCODE_APOSTROPHE, '\'', '"'}, {SDL_SCANCODE_GRAVE, '`', '~'},
                                        {SDL_SCANCODE_COMMA, ',', '<'},       {SDL_SCANCODE_PERIOD, '.', '>'},
                                        {SDL_SCANCODE_SLASH, '/', '?'}};
    static const UsKey digits[] = {{SDL_SCANCODE_1, '1', '!'}, {SDL_SCANCODE_2, '2', '@'}, {SDL_SCANCODE_3, '3', '#'},
                                   {SDL_SCANCODE_4, '4', '$'}, {SDL_SCANCODE_5, '5', '%'}, {SDL_SCANCODE_6, '6', '^'},
                                   {SDL_SCANCODE_7, '7', '&'}, {SDL_SCANCODE_8, '8', '*'}, {SDL_SCANCODE_9, '9', '('},
                                   {SDL_SCANCODE_0, '0', ')'}};
    for (const UsKey& key : punctuation) {
        if (key.scancode == scancode) {
            return &key;
        }
    }

    for (const UsKey& key : digits) {
        if (key.scancode == scancode) {
            return &key;
        }
    }

    return nullptr;
}

// Whether the active host layout types Latin letters.
inline bool latin_layout() {
    for (int scancode = SDL_SCANCODE_A; scancode <= SDL_SCANCODE_Z; ++scancode) {
        const SDL_Keycode key = SDL_GetKeyFromScancode(SDL_Scancode(scancode));
        if (key >= SDLK_a && key <= SDLK_z) {
            return true;
        }
    }

    return false;
}

inline bool us_letter(SDL_Scancode scancode) {
    return scancode >= SDL_SCANCODE_A && scancode <= SDL_SCANCODE_Z;
}

// The US-layout key code of a printable key, the host's own `fallback` for every other key.
inline SDL_Keycode us_keycode(SDL_Scancode scancode, SDL_Keycode fallback) {
    if (us_letter(scancode)) {
        return SDLK_a + (scancode - SDL_SCANCODE_A);
    }

    const UsKey* key = us_key(scancode);
    return key ? SDL_Keycode(key->plain) : fallback;
}

// The character a printable key types on the US layout, 0 for other keys and for shortcuts (Ctrl, Alt, Cmd).
inline char us_character(SDL_Scancode scancode, uint16_t modifiers) {
    if (modifiers & (KMOD_CTRL | KMOD_ALT | KMOD_GUI)) {
        return 0;
    }

    const bool shift = modifiers & KMOD_SHIFT;
    if (us_letter(scancode)) {
        const bool caps = modifiers & KMOD_CAPS;
        return char((shift != caps ? 'A' : 'a') + (scancode - SDL_SCANCODE_A));
    }

    const UsKey* key = us_key(scancode);
    return !key ? 0 : shift ? key->shifted : key->plain;
}
}
