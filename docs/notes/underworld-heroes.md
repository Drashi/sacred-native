# Underworld starter heroes

The Underworld campaign selects exported heroes of level 25 or higher. Completing the Ancaria campaign is not
required: export a suitable hero through the in-game Escape menu. Sacred Gold also supplies prepared Dwarf and
Daemon heroes for players who want to start Underworld immediately.

The GOG package contains these exported characters in `__support/save/save/hero06.pax` and `hero07.pax`.
An extracted GOG installation can retain these installer copies without having them in the game's `Save` folder.
Without initialization, the original game sees no exported heroes in a new Sacred Native profile.

`Startup::seed_heroes` initializes these optional exports before any guest initializer runs. It finds
`heroNN.pax` files in `__support/save/save` using the existing case-insensitive, bounded installation/profile path
resolver. It copies only missing slots into the profile's `Save` folder, preserving both profile exports and exports
already available from the installation. Settings, saved campaigns and the installation remain unchanged.

Each copy is prepared in a private temporary directory and published using a hard link within the profile, so an
incomplete copy is never visible as a hero and an existing destination cannot be replaced. The source installation
file is copied, not linked to the profile. Staging directories are removed after success or failure.

Once all slots have been handled, `.gog-heroes-initialized` in the profile records completion. This also migrates
existing profiles, but later launches do not restore deliberately deleted heroes or replace later exports. Missing
or empty installer directories do not mark initialization complete. Initialization errors are logged with
`PROFILE_HEROES` and retried on a later launch without preventing startup.

No hero files are included in Sacred Native. This uses only the player's local installation; profiles without GOG
installer data continue to work with their own exported characters.

`profile_starter_heroes` tests initialization, existing exports and campaigns, repeated launches and deletion,
case-insensitive paths, missing data, retries, path containment and concurrent initialization using synthetic files.
The fixtures are opaque placeholder bytes; the original game's character loader remains responsible for the PAX
format. With game assets, `profile_guest_exports` also checks guest enumeration, handles and byte-identical reads of
the real GOG presets. Selecting a hero and starting its campaign still requires an in-game check.
