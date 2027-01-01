#include "cliopts.h"
#include "configfile.h"
#include "pc_main.h"
#include "platform.h"
#include "macros.h"

#include <strings.h>
#include <stdlib.h>
#define __NO_MINGW_LFS //Mysterious error in MinGW.org stdio.h
#include <stdio.h>
#include <string.h>

struct CLIOptions gCLIOpts;

static void print_help(void) {
    printf("sm64coopdx\n");
#if defined(_WIN32)
    printf("--console                 Enables the Windows console.\n");
#endif
    printf("--savepath SAVEPATH       Overrides the default save/config path ('!' expands to executable path).\n");
    printf("--configfile CONFIGNAME   Saves the configuration file as CONFIGNAME.\n");
    printf("--hide-loading-screen     Hides the loading screen before the menu boots up.\n");
    printf("--fullscreen              Starts the game in full screen mode.\n");
    printf("--windowed                Starts the game in windowed mode.\n");
    printf("--width WIDTH             Sets the window width.\n");
    printf("--height HEIGHT           Sets the window height.\n");
    printf("--skip-intro              Skips the Peach and Lakitu intros when on a zero star save.\n");
    printf("--p2p-host [PORT]         Starts the game and hosts a P2P lobby on PORT (default: config p2p_port).\n");
    printf("--p2p-join IP [PORT]      Starts the game and joins a P2P host at IP:PORT (an invite 'p2p:IP:PORT' also works).\n");
    printf("--p2p-public-ip IP        Public IP announced in P2P invites (needed when behind NAT).\n");
    printf("--p2p-relay IP[:PORT]     Route P2P traffic through a relay server (tools/p2p_relay.c).\n");
    printf("--p2p-room CODE           Relay room code (generated invite: 'p2p-relay:IP:PORT:CODE').\n");
    printf("--playername PLAYERNAME   Starts the game with a specific playername.\n");
    printf("--playercount PLAYERCOUNT Starts the game with a specific player count limit.\n");
    printf("--skip-update-check       Skips the update check when loading the game.\n");
    printf("--no-discord              Disables discord integration.\n");
    printf("--disable-mods            Disables all mods that are already enabled.\n");
    printf("--enable-mod MODNAME      Enables a mod.\n");
    printf("--headless                Enable Headless mode.\n");
#if defined(_WIN32)
    printf("--backend                 Sets the backend to either 'opengl' or 'directx'.");
#endif
}

static inline int arg_string(const char *name, const char *value, char *target, int maxLength) {
    const unsigned int arglen = strlen(value);
    if (arglen >= (unsigned int) maxLength) {
        fprintf(stderr, "Supplied value for `%s` is too long.\n", name);
        return 0;
    }
    snprintf(target, maxLength, "%s", value);
    return 1;
}

static inline int arg_uint(UNUSED const char *name, const char *value, unsigned int *target) {
    const unsigned long int v = strtoul(value, NULL, 0);
    *target = v;
    return 1;
}

bool parse_cli_opts(int argc, char* argv[]) {
    // initialize options with false values
    memset(&gCLIOpts, 0, sizeof(gCLIOpts));
    gCLIOpts.enableMods = NULL;
#if defined(_WIN32)
    gCLIOpts.backend = -1;
#endif

    for (int i = 1; i < argc; i++) {
#if defined(_WIN32)
        if (!strcmp(argv[i], "--console")) {
            gCLIOpts.console = true;
        } else if (!strcmp(argv[i], "--savepath") && (i + 1) < argc) {
#else
        if (!strcmp(argv[i], "--savepath") && (i + 1) < argc) {
#endif
            arg_string("--savepath", argv[++i], gCLIOpts.savePath, SYS_MAX_PATH);
        } else if (!strcmp(argv[i], "--configfile") && (i + 1) < argc) {
            arg_string("--configfile", argv[++i], gCLIOpts.configFile, SYS_MAX_PATH);
        } else if (!strcmp(argv[i], "--hide-loading-screen")) {
            gCLIOpts.hideLoadingScreen = true;
        } else if (!strcmp(argv[i], "--fullscreen")) {
            gCLIOpts.fullscreen = 1;
        } else if (!strcmp(argv[i], "--windowed")) {
            gCLIOpts.fullscreen = 2;
        } else if (!strcmp(argv[i], "--width")) {
            arg_uint("--width <width>", argv[++i], &gCLIOpts.width);
        } else if (!strcmp(argv[i], "--height")) {
            arg_uint("--height <height>", argv[++i], &gCLIOpts.height);
        } else if (!strcmp(argv[i], "--skip-intro")) {
            gCLIOpts.skipIntro = true;
        } else if (!strcmp(argv[i], "--p2p-host")) {
            gCLIOpts.network = NT_HOST;
            gCLIOpts.networkPort = 0;
            if ((i + 1) < argc && argv[i + 1][0] != '-') {
                arg_uint("--p2p-host <port>", argv[++i], &gCLIOpts.networkPort);
            }
        } else if (!strcmp(argv[i], "--p2p-join") && (i + 1) < argc) {
            gCLIOpts.network = NT_PEER;
            arg_string("--p2p-join <ip>", argv[++i], gCLIOpts.joinIp, IP_MAX_LEN);
            gCLIOpts.networkPort = DEFAULT_PORT;
            // accept a full relay invite ("p2p-relay:IP:PORT:CODE") as the IP argument
            if (!strncmp(gCLIOpts.joinIp, "p2p-relay:", 10)) {
                char* body = gCLIOpts.joinIp + 10;
                char* roomSep = strrchr(body, ':');
                if (roomSep != NULL && roomSep[1] != '\0') {
                    snprintf(gCLIOpts.p2pRoom, sizeof(gCLIOpts.p2pRoom), "%s", roomSep + 1);
                    *roomSep = '\0';
                    char* portSep = strrchr(body, ':');
                    if (portSep != NULL) {
                        gCLIOpts.networkPort = (unsigned int)strtoul(portSep + 1, NULL, 10);
                        *portSep = '\0';
                    }
                    snprintf(gCLIOpts.p2pRelay, sizeof(gCLIOpts.p2pRelay), "%s:%u",
                             body, gCLIOpts.networkPort ? gCLIOpts.networkPort : 7779);
                    snprintf(gCLIOpts.joinIp, sizeof(gCLIOpts.joinIp), "%s", body);
                }
            // accept a full invite ("p2p:IP:PORT") as the IP argument
            } else if (!strncmp(gCLIOpts.joinIp, "p2p:", 4)) {
                memmove(gCLIOpts.joinIp, gCLIOpts.joinIp + 4, strlen(gCLIOpts.joinIp) - 3);
                char* sep = strrchr(gCLIOpts.joinIp, ':');
                if (sep != NULL && (sep[-1] == ']' || strchr(gCLIOpts.joinIp, '.') != NULL)) {
                    gCLIOpts.networkPort = (unsigned int)strtoul(sep + 1, NULL, 10);
                    *sep = '\0';
                }
            }
            if ((i + 1) < argc && argv[i + 1][0] != '-') {
                arg_uint("--p2p-join <port>", argv[++i], &gCLIOpts.networkPort);
            }
        } else if (!strcmp(argv[i], "--p2p-public-ip") && (i + 1) < argc) {
            arg_string("--p2p-public-ip <ip>", argv[++i], gCLIOpts.p2pPublicIp, IP_MAX_LEN);
        } else if (!strcmp(argv[i], "--p2p-relay") && (i + 1) < argc) {
            arg_string("--p2p-relay <ip[:port]>", argv[++i], gCLIOpts.p2pRelay, MAX_CONFIG_STRING);
        } else if (!strcmp(argv[i], "--p2p-room") && (i + 1) < argc) {
            arg_string("--p2p-room <code>", argv[++i], gCLIOpts.p2pRoom, MAX_CONFIG_STRING);
        } else if (!strcmp(argv[i], "--playername") && (i + 1) < argc) {
            arg_string("--playername <playername>", argv[++i], gCLIOpts.playerName, MAX_CONFIG_STRING);
        } else if (!strcmp(argv[i], "--playercount") && (i + 1) < argc) {
            arg_uint("--playercount <playercount>", argv[++i], &gCLIOpts.playerCount);
        } else if (!strcmp(argv[i], "--skip-update-check")) {
            gCLIOpts.skipUpdateCheck = true;
        } else if (!strcmp(argv[i], "--no-discord")) {
            gCLIOpts.noDiscord = true;
        } else if (!strcmp(argv[i], "--disable-mods")) {
            gCLIOpts.disableMods = true;
        } else if (!strcmp(argv[i], "--enable-mod") && (i + 1) < argc) {
            gCLIOpts.enabledModsCount++;
            if (gCLIOpts.enableMods == NULL) {
                gCLIOpts.enableMods = malloc(sizeof(char*));
            } else {
                gCLIOpts.enableMods = realloc(gCLIOpts.enableMods, sizeof(char*) * gCLIOpts.enabledModsCount);
            }
            gCLIOpts.enableMods[gCLIOpts.enabledModsCount - 1] = strdup(argv[++i]);
        } else if (!strcmp(argv[i], "--headless")) {
            gCLIOpts.headless = true;
#if defined(_WIN32)
        } else if (!strcmp(argv[i], "--backend") && (i + 1) < argc) {
            if (!strcmp(argv[i + 1], "opengl")) {
                gCLIOpts.backend = GAPI_GL;
            } else if (!strcmp(argv[i + 1], "directx")) {
                gCLIOpts.backend = GAPI_D3D11;
            }
#endif
        } else if (!strcmp(argv[i], "--help")) {
            print_help();
            return false;
        }
    }

    return true;
}
