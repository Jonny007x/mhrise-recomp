package io.github.iamwilmar.mhriseport;

// What identifies this game in the user's files: the rest of the start screen is the same in every port.
// Lo que distingue a este juego en los archivos del usuario: el resto de la pantalla de inicio es igual en cada port.
final class Game {
    static final String NAME = "Monster Hunter Rise (JP)";
    // JP region title ID. Verified from multiple sources: the Japanese MHR base game uses 0100559011740000.
    // The WW release used by the upstream port is 0100B04011742000.
    static final long APP_ID = 0x0100559011740000L;
    // JP v16.0.1 build ID is NOT published anywhere reliable (cheat sites only carry the first 8 bytes, and mix
    // versions). Guessing it would be wrong and is explicitly avoided here. The port instead accepts the JP 16.0.1
    // ExeFS supplied by the user, checks its title ID + RomFS update marker, and records the actual build ID at
    // runtime for saves/cheats/logs. See JP_PORT.md for the risk this carries.
    static final String VERSION = "16.0.1 (JP)";
    static final String BUILD_ID = "";  // empty: no hardcoded hash check; the real ID is read from the user's main
    static final String ROMFS_MARKER = "re_chunk_000.pak";  // relative to the RomFS root
    static final String UPDATE_MARKER = "re_chunk_000.pak.patch_015.pak";  // same 16.0.1 pak present in JP RomFS
    static final String DLC_MARKER = "re_dlc_000.pak";  // in the root of each DLC RomFS (null: game without DLC)

    private Game() {}
}
