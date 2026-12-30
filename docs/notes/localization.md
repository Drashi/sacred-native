# Text and voice localization

**Validation status: preliminary.** Automated tests and limited macOS ARM64 interactive checks have passed, but the
feature has not been tested thoroughly in game. Existing saves across language changes, full text/voice coverage,
other platforms and non-Latin fonts still require qualification.

Sacred Native can select installed text and voice packages without changing `Sacred.exe`. The launcher's
Settings page has independent **Text language** and **Voice language** selectors, each with a
**Default** choice and an **Add...** button. Choices are saved immediately. Equivalently, set `LANGUAGE : IT` for
Italian text and `AUDIO_LANGUAGE : US` for English voices in the
**profile's** `Settings.cfg`, then restart the game. On macOS that file normally lives at
`~/Library/Application Support/Sacred Native/Sacred Gold/Settings.cfg`; on Linux it lives at
`~/.local/share/Sacred Native/Sacred Gold/Settings.cfg`. A `--profile` argument selects a separate profile.

## Importing a language

Press **Add...** next to the relevant selector, choose the source file in the system file browser, and select its language:

| Setting | Source to choose | Default |
| --- | --- | --- |
| Text language | One decoded `global.res` file | Embedded English text |
| Voice language | One `sound.pak` archive | Installed voices and sound effects |

On macOS, the native open panel includes a **Language** dropdown; choose the language and press **Open** to import.
On Linux, the desktop's zenity or kdialog file chooser is followed by a language selection dialog, using the same
desktop helpers as game-folder selection. For a language without a built-in label, choose **Other...** and enter its
safe language code. The formats contain no reliable language name, so the user assigns the language instead of the
importer guessing it from the filename. Cancelling leaves the installed packs and selected language unchanged.
File validation and copying remain in the shared C++ importer.

The importer validates the source, copies it into Sacred Native's private profile, validates the copy, and installs
it by rename. It selects the imported language automatically, preserving the other choice. An existing pack
requires an explicit **Replace** click after the source passes validation. Failed validation or copying preserves the
previous pack. Replacement failures attempt rollback; a backup that cannot be restored is retained with its path in
the error. The source and game installation are never written. Moving or removing the downloaded source afterwards
does not affect the imported copy. Compatible resources already present in the profile or installation remain
available for earlier configurations. No user needs to create or rename localization directories manually.

## Paths and configuration

Use the game's codes: `US DE FR SP IT PL HU JP VC RU CZ`. For example, Italian text belongs at
`scripts/it/global.res` and its audio package at `PAK/sound.it.pak`; Spanish uses `scripts/sp/global.res` and
`PAK/sound.sp.pak`. There is no language allowlist: other codes
can select text too. Codes are trimmed, converted to ASCII lower case, and must have 2–15 characters, beginning
with a letter and containing only letters, digits, hyphens or underscores. Use uppercase codes in Settings.cfg
for the original game's own language-dependent behavior; its code matching is case sensitive.

Paths use Startup's existing case-insensitive installation/profile filesystem, including its traversal,
symlink-escape and case-collision checks. An external resource in the profile overlays the installation's resource.
The installation is only read. No converted files are written. A missing, unreadable, malformed or incompatible
resource logs a reason and retains the original embedded English table. An absent or invalid LANGUAGE also retains
the embedded table. Restart after changing settings or resource files: both successful selection and fallback are
cached for the Menu lifetime.

Missing or invalid localized audio retains the existing `PAK/sound.pak`, including a profile overlay if present.
This fallback is the installed package's language, which may already be Italian. Text and audio fall back independently.
The Default voice choice (no AUDIO_LANGUAGE key) also retains that package, even when a text
language is selected. Default text (`LANGUAGE : EMBEDDED`) retains the embedded text without changing the voice
choice. EMBEDDED is a reserved text-source value; it never resolves an external scripts directory. This explicit
value matters because the original executable writes LANGUAGE US on exit when the key was absent.
The selectors list only languages with validated files in the installation or profile, separately for text
and voices. The launcher checks text structure, UTF-16 and compatibility against the supported executable's embedded
table; it checks audio headers, slot counts, flags and sample ranges. Compatible selections have a green status, and
rejected packs are excluded with a reason below their selector. Both selectors keep a Default fallback;
its validation status is also shown where applicable. If a configured language becomes
unavailable, the selector shows its fallback and a warning; the stored code is preserved until you change that choice.
It is not added back as a selectable language just because it appears in Settings.cfg. The play-page summary also
shows the fallback instead of claiming an unavailable language is active.
Game execution only reads localization files; installing and replacing private copies happens in the launcher's
import dialog. Supply the original audio package for each language yourself; the feature selects existing recordings
and cannot translate or synthesize missing voices.
Restart the game after changing language or audio files. Music and movie soundtracks are outside this feature.

Fonts and their glyph coverage are unchanged. UTF-16 validation is not a guarantee of correct display in every
script; non-Latin languages have not been visually qualified. Partial translations and resources from other game
versions may be rejected; they must contain the same ordered IDs and record flags as the supported executable.

## Adding another installed language

The C++ runtime already provides generic text and voice localization infrastructure. Sacred Native does not include
language packs, download translations, or convert recordings into other languages. Only the local English and Italian
resources were verified during development; the other recognized language names are labels, not supplied assets.

To add German, for example, put legally obtained compatible files under the installation or the profile:

```text
scripts/de/global.res
PAK/sound.de.pak
```

Reopen the launcher's Settings page to refresh the list. The text file adds German to Text language; the audio file
adds German to Voice language. Text and voices can be installed independently.
Additional safe language codes also appear
automatically, using the code as their label when no built-in name exists. No runtime changes or recompilation are
required to install another compatible pack. Restart the game to apply the selected languages.

Discovery uses case-insensitive paths, the profile overlay, and the same language-code normalization as the runtime.
Case-colliding paths, files escaping their root through symlinks, empty files and unreadable files are not offered.
Text and voice choices require regular files. Discovery and runtime selection use the same C++ validators in
`runtime/process/localization.{h,cpp}`.
The runtime checks files again on startup because they may have changed since discovery. An unsupported or missing
executable prevents the launcher from offering text packs whose compatibility it cannot establish; voice validation
remains independent. A filename and a valid container do not establish a translation's language, quality or completeness.

The fallback audio file `PAK/sound.pak` is shown as Default because it contains no reliable language metadata.
Backups stored elsewhere are not silently imported or added to the menu. Installing a named audio pack does not
require replacing that existing file. The English backup can, for example, be copied into the profile as
`PAK/sound.us.pak` while keeping the installed Italian audio unchanged.

## Why the GOG executable ignores global.res

The supported executable is identified by SHA-256
`db9b86a44c8c1cc8c5ed9e3f427121ab8b4ed62760861e58995f10af9d971e74` and PE timestamp `0x452F85C7`.
Disassembly of the local English GOG Sacred Gold 2.28 executable confirms:

- WinMain sets the default language to DE, loads Settings.cfg through `loadSettings` (`0x813CB0`, called at
  `0x817D81`), then checks the command line for a language override. The language-code table at `0x899394`
  has eleven 16-byte entries: `US DE FR SP IT PL HU JP VC RU CZ`.
- After selecting a code, WinMain formats a `SCRIPTS/<code>/global.res` path and calls `cTextTable_load`
  (`0x80E680`, call at `0x817DDB`). The loader never reads its path argument. It calls FindResourceA with type
  `BINARY`, ID 107, and module 0, followed by LoadResource, SizeofResource and LockResource. It allocates a separate
  decoded buffer, then calls the obsolete FreeResource API.
- The resource directory entry's language is 1031, even though its actual text is English. PE resource language
  selection cannot select Italian text that the executable does not contain.
- The decoder at `0x80E70B`–`0x80E73A` XORs adjacent 16-bit encoded words and applies `0x45AD` to the first word.
  These addresses describe the inspected executable; the implementation does not read or patch these addresses.

[SacredBild's reverse-engineering notes](https://github.com/kirides/sacred-bild/blob/main/docs/RE_NOTES.md#language-files)
provided the initial hypotheses. The evidence below was checked against local files rather than assumed from that
reference. Existing Sacred Native localization of some port-owned UI strings is separate from the game's text table.

## Verified binary format

All integer fields are little endian. There is no magic signature or version header; the first four bytes are a
record count. The decoded resource contains:

| Location | Value |
| --- | --- |
| 0 | uint32 record count N |
| 4 + 16*i | uint32 text ID |
| 8 + 16*i | uint32 byte offset relative to byte 4 |
| 12 + 16*i | uint32 flags |
| 16 + 16*i | uint32 text byte length |
| 4 + offset | length-delimited UTF-16LE text |

Text lengths exclude any added terminator. The guest allocates a terminated copy when looking up text. Empty text,
embedded NULs, shared text ranges, different string-data ordering, and even-sized trailing data are safe and preserved;
neither packed offsets nor identical file sizes are required. The supplied Italian table includes embedded NULs in
one entry. The observed flags are 0, 1, 3 and 5; their semantics are not changed by this implementation.

Let P[i] be a decoded word and C[i] an encoded word:

```text
C[-1] = 0x45AD
C[i]  = P[i] XOR C[i-1]
P[i]  = C[i] XOR C[i-1]
```

Each operation is performed explicitly on little-endian bytes. Odd-sized input is rejected before modification.
For example, the synthetic decoded bytes `00 00 01 00 FF FF 34 12` encode to `AD 45 AC 45 53 BA 67 A8`.

The local executable's BINARY/107 resource is 2,760,574 bytes, RVA `0x016C9A98`. Decoding every word produced a
byte-for-byte match with the original English external backup:

```text
English decoded SHA-256: 6f8ea02d0e73a73c24739ab634b76d29ba77d628fdec4fb1e29ccbc50c619c5a
Italian decoded SHA-256: 0040c7215c327e4253cbf7c6c67a1c29b3f3287348632e295de42752f47ac8d2
```

English and Italian both contain 23,123 strictly ascending IDs with identical flags (23,119 records with flag 0,
two with 1, one with 3, one with 5). Italian is 2,858,172 bytes and changes 20,664 text records. In both files the
directory ends at byte 369,972, all referenced ranges are in bounds, and the final string ends at EOF. The English
first record is ID 49, offset 369,968, flags 0, length 16. The Italian first record has the same metadata; later
offsets and lengths differ. Neither file has unpaired UTF-16 surrogates. No proprietary fixture is committed.

LANGUAGE selects a directory, not the language inferred from its contents. A translation installed under `us` is
selected by `US` regardless of its actual wording; file and language assignment must be checked by the user.

## Compatibility and integration

`cTextTable` uses signed-ID binary search (`0x80F5E0`, `0x80F690`) and also exposes entries by table index
(`0x80F6F0`). Out-of-order records cannot be passed directly to it, and missing IDs can affect callers even when
individual lookups appear to tolerate them. The current policy requires exactly the baseline ordered IDs and flags.
It deliberately falls back instead of merging partial tables, guessing missing records or silently sorting IDs.
String offsets, lengths, contents and total file sizes can differ.

`runtime/process/language.h` contains language normalization. `runtime/process/localization.{h,cpp}` contains bounded
reading, validation, compatibility checking and chained-XOR conversion, shared by the launcher and runtime.
The launcher's embedded-reference reader uses the existing Loader and Memory abstractions: it verifies the supported
SHA-256 before parsing PE data, bounds-checks the resource tree and reads BINARY/107 without executing guest code.
`runtime/win32/localization.{h,cpp}` resolves files through Startup, logs selection and fallback, and registers audio
replacement. External files must be decoded global.res tables, as supplied by the original
game directories. Encoded PE blobs must first be decoded by their provider; they are not accepted as external tables.
Files are limited to 64 MiB (well above the verified tables). Validation checks the count before multiplication,
uses subtraction for offset/length bounds, requires even offsets and lengths, validates signed ID ordering and
UTF-16 surrogate pairs, and rejects unknown flags. Referenced ranges are sorted and overlapping ranges scanned only
once, preventing repeated references to a long string from causing quadratic validation time.

`runtime/launcher/languages.cpp` owns discovery and validated imports for the settings model. Its staging directories
are unique and reside beside their destinations so installation by rename stays on the same filesystem. Existing
case-insensitive destination components are reused; collisions, symlink destinations and profiles inside the game
installation are rejected. Sources are copied, not moved. A failed replacement retains or restores the previous pack.

`main.cpp` reads LANGUAGE using the existing `read_setting` function and Startup's resolved Settings.cfg path after
Startup seeds the profile, before any guest initializer or WinMain executes. There is no need to observe uninitialized
guest memory. The runtime constructs the guest command line from the executable path alone; it exposes no language
argument that could disagree with this selection.

Menu's FindResourceA handler recognizes only BINARY/107 of the SHA-256-qualified Sacred executable. It reads the
embedded table, asks the localization module to prepare a replacement, and copies a successful result into the
existing guest Heap. The bytes are encoded because the original loader will decode them itself. PE image bytes and
the PE directory remain untouched. Unrelated resources follow their existing path.

The existing resources_ map owns the association from the original PE data-entry address (HRSRC) to the selected
guest data address and size. FindResourceA caches that association once, including fallback. LoadResource returns
the selected guest address (HGLOBAL), LockResource accepts that same address, and SizeofResource reports the selected
byte size. FreeResource retains the data, matching its existing Win32 behavior. The Menu owns the replacement heap
allocation and releases it on destruction, after guest threads have been stopped by the normal runtime shutdown.
No host pointer is exposed as a guest address. The game still owns and frees its separate decoded text-table copy.

Alternatives considered were a hook replacing cTextTable_load, patching the guest language global, and changing the
PE resource directory. The resource boundary keeps the original decode/allocation path, needs no executable-specific
code addresses, and gives all resource APIs one consistent cache entry. Generic file redirection alone cannot help
because this executable never opens global.res.

Save-file layout and save/load code are unchanged. Sacred stores its selected language in hero/save headers; the
reference describes loading as logging the language rather than rejecting a different one. Cross-language save
loading still needs interactive qualification. Existing saves and original installation assets are not rewritten.

## Audio selection and container validation

The original cMSS constructor (`0x676200`) opens `PAK/sound.pak` once and keeps its file handle. Its archive read at
`0x676631` consumes a 256-byte header. The sound player (`0x693510`) uses an implicit numeric slot, seeks to the
stored sample offset and reads its length; it does not select another archive from LANGUAGE. Its first use can
occur during the startup movies, before the rest of audio setup. These observations were checked against the local
executable as well as the SacredBild notes.

`select_localized_sound` runs immediately after Startup is constructed, before any guest initializer executes.
It reads AUDIO_LANGUAGE independently from LANGUAGE, uses the same normalization rules, resolves
`PAK/sound.<code>.pak` through Startup,
validates its directory, then registers the existing `replace_file("PAK/sound.pak", path)` read-only replacement.
The original guest loader, file offsets, handles, caches and Miles decoder continue to operate normally. Writes
still resolve to the private profile; the replacement never redirects a write into the selected package.
No guest memory offsets, executable patches or changes to the mixer are needed. The filename convention also
matches [SacredBild's language importer](https://github.com/kirides/sacred-bild/blob/main/import-language.ps1).

The supported format is `SND` followed by version byte 1, a little-endian uint32 slot count at byte 4, padding to
byte 256, then 50,000 12-byte entries `{flags, absolute file offset, byte length}`. IDs are the array indices, so a
missing recording is represented by a zero entry, not by removing its slot. Present entries use flags 32 or 33.
Both RIFF and MP3 payloads occur, along with a zero-filled reserved sample in both original packages. The selector
therefore validates the container and ranges without trying to decode or identify the language of every recording.
Payload corruption inside an otherwise valid range is left to the existing decoder.

Validation requires the supported header and slot count before allocating the directory, rejects truncated indices,
unknown flags, nonzero empty entries, directory-pointing offsets, zero-sized present samples and out-of-file ranges.
Bounds use subtraction after checking the offset. File size is limited to signed 32-bit seek range and each sample
to 64 MiB. Only the header and 600,000-byte directory are read during selection; the full archive stays on disk.
Errors are logged once with `LOCALIZATION_AUDIO`, and no replacement is registered on failure.

The local English backup is 392,442,091 bytes with 6,598 present samples; Italian is 433,969,219 bytes with 6,528.
Both have 50,000 slots and every present range fits inside its file. There are 6,523 shared present slots, 75 present
only in English and five only in Italian. Shared slots have the same flags; offsets, lengths and recordings can differ.
The maximum observed sample sizes are 939,128 and 927,869 bytes respectively. Requiring identical present-slot sets
would incorrectly reject the supplied Italian package. Missing samples retain the original engine's behavior;
this implementation does not merge individual English recordings into a localized archive.

## Build and tests

The feature adds no third-party dependencies. Follow [CONTRIBUTING.md](../../CONTRIBUTING.md) to build the pinned
dependency prefixes and generate the game module from your own installation. Python is used by the existing
translator and test tooling, never to select, import or convert localization resources.

```sh
cmake -S . -B build/localization -DSACRED_BUILD_GAME=ON -DSACRED_GAME_MODULE=ON \
  -DSACRED_ASSETS="/path/to/Sacred Gold" \
  -DSACRED_GENERATED_DIR="$PWD/build/game/generated"
cmake --build build/localization -j 8
ctest --test-dir build/localization --output-on-failure
tools/check_format.sh
git diff --check
```

Without game assets, `launcher_settings` and `localization_format` use synthetic fixtures. They cover normalization,
resource parsing, malformed data, offset/length overflow, known XOR vectors, compatibility, importing private copies,
replacement confirmation, preservation on failure, path case and symlinks, independent settings and staging cleanup.
With SACRED_ASSETS, `localization_resources` exercises guest resource handles, sizes, repeated requests, unchanged PE
resources, allocation lifetime and audio redirection.
No proprietary fixtures, captures or recordings are committed.

Text and voice localization do not depend on movie decoding. Their tests can also run with movie playback disabled:

```sh
cmake -S . -B build/no-movies -DSACRED_MOVIES=OFF -DSACRED_BUILD_GAME=OFF \
  -DSACRED_ASSETS="/path/to/Sacred Gold"
cmake --build build/no-movies --target launcher_settings_tests localization_tests -j 8
ctest --test-dir build/no-movies -R 'launcher_settings|localization' --output-on-failure
```

Development verification used macOS ARM64 and the supported English GOG Sacred Gold 2.28 assets. The full 37-test
regression suite and the three focused no-movie-build tests passed. Launcher import controls were exercised with
private profiles for English/Italian resources. Linux execution and additional translations require qualification.
The strict portability compilation checks passed with clang; the host-API scan reports two pre-existing
`/proc/self/exe` uses in the launcher and main runtime, so the complete portability gate is not green.

## Manual qualification and limitations

Use a separate profile or a copy of existing saves for interactive checks:

1. Start with Default text, then import Italian text and verify menus, dialogue, accents and quest descriptions.
2. Switch text and voices independently and confirm both the displayed wording and audible dialogue after restart.
3. Load an existing hero after changing language, inspect its quests and inventory, save and reload normally.
4. Check missing or invalid resources and the display/render-scale settings used for normal play.

Fonts and their glyph coverage are unchanged. Non-Latin scripts, other translations, full dialogue coverage and
cross-language loading of existing saves are not qualified by the automated tests. Save-file layout and save/load
code are unchanged. An intermittent Italian HD glyph artifact observed during development was not reproduced in
controlled reruns; broad HD/font compatibility is not claimed.

Container validation does not identify a recording's spoken language or decode every sound sample. Movie and music
localization, translation downloads, font import and merging partial text tables are outside this implementation.
