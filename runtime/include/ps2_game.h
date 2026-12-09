/* ps2_game.h -- which game this runtime is built for.
 *
 * CMake's PS2_GAME option (ac5 | aczero) defines PS2_GAME_ACZERO=1 for Ace
 * Combat Zero.  Everything that depends on one executable's addresses must be
 * guarded by PS2_GAME_AC5 (or have a per-game value here).  See docs/RUNTIME.md.
 */
#ifndef PS2_GAME_H
#define PS2_GAME_H

#ifndef PS2_GAME_ACZERO
#define PS2_GAME_ACZERO 0
#endif
#define PS2_GAME_AC5 (!PS2_GAME_ACZERO)

#if PS2_GAME_ACZERO

#define PS2_GAME_ID            "SLUS-21346"
#define PS2_GAME_ELF           "SLUS_213.46"
#define PS2_GAME_NAME          "Ace Combat Zero"
#define PS2_GAME_TITLE         "Ace Combat Zero - The Belkan War"
#define PS2_GAME_SETTINGS_FILE "aczero_settings.ini"
#define PS2_GAME_PIPELINE_FILE "aczero_pipelines"
#define PS2_GAME_SAVE_DIR      "saves-aczero"
/* A radio archive on the disc, for file self-tests. */
#define PS2_GAME_RADIO_ARCHIVE "cd:\\STREAM\\RADIOUSA.PAC"

/* End of .text; data patches below this are refused. */
#define PS2_GAME_CODE_END      0x00389720u
/* The EE sound library's count of SPU transfers issued (NUSNDSTR). */
#define PS2_GAME_NUSNDSTR_SEQ  0x004233ECu
/* libdbc 3.02 accepts only a dbcman.irx version of 0x031x. */
#define PS2_GAME_DBC_VERSION   0x0310u

#else

#define PS2_GAME_ID            "SLUS-20851"
#define PS2_GAME_ELF           "SLUS_208.51"
#define PS2_GAME_NAME          "Ace Combat 5"
#define PS2_GAME_TITLE         "Ace Combat 5 - The Unsung War"
#define PS2_GAME_SETTINGS_FILE "ac5_settings.ini"
#define PS2_GAME_PIPELINE_FILE "ac5_pipelines"
#define PS2_GAME_SAVE_DIR      "saves"
#define PS2_GAME_RADIO_ARCHIVE "cd:\\BIN\\RADIOEE.PAC"

#define PS2_GAME_CODE_END      0x003992C0u
#define PS2_GAME_NUSNDSTR_SEQ  0x0047EC9Cu
#define PS2_GAME_DBC_VERSION   0x0300u

#endif

#endif
