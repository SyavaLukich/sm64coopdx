#include <stdio.h>
#include "djui.h"
#include "djui_panel.h"
#include "djui_panel_menu.h"
#include "djui_panel_host_mods.h"
#include "djui_panel_host_settings.h"
#include "djui_panel_host_save.h"
#include "djui_panel_host_message.h"
#include "game/save_file.h"
#include "pc/network/network.h"
#include "pc/utils/misc.h"
#include "pc/configfile.h"
#include "pc/update_checker.h"
// P2P phase 9: NAT-статус/инвайт и копирование в буфер обмена
#include <SDL2/SDL.h>
#include "djui_popup.h"
#include "pc/network/p2p/p2p.h"

static struct DjuiRect* sRectPort = NULL;
static struct DjuiInputbox* sInputboxPort = NULL;
static struct DjuiText* sTextInvite = NULL; // P2P phase 6
static struct DjuiText* sTextNat = NULL;    // P2P phase 9

// P2P phase 6/9: строка инвайта под полем порта. Строит актуальный инвайт
// (хост: секрет транспорта; до хоста: реле > конфиг > авто-обнаружение).
static bool djui_panel_host_invite_build(char* out, size_t outSize) {
    out[0] = '\0';
    if (gNetworkType == NT_HOST && gNetworkSystem != NULL) {
        gNetworkSystem->get_lobby_secret(out, (u32)outSize);
    } else if (configP2pRelay[0] && configP2pRoom[0]) {
        snprintf(out, outSize, "p2p-relay:%s:%s", configP2pRelay, configP2pRoom);
    } else if (configP2pPublicIp[0]) {
        snprintf(out, outSize, "p2p:%s:%u", configP2pPublicIp, configP2pPort ? configP2pPort : DEFAULT_PORT);
    } else if (p2p_detected_endpoint() != NULL) {
        snprintf(out, outSize, "p2p:%s", p2p_detected_endpoint());
    }
    return out[0] != '\0';
}

static void djui_panel_host_nat_text_set(void) {
    if (sTextNat == NULL) { return; }
    const char* text = "";
    u8 r = 180, g = 180, b = 180;
    if (configP2pRelay[0]) {
        text = DLANG(HOST, NAT_RELAY);
    } else {
        switch (p2p_nat_status()) {
            case P2P_NAT_PUBLIC:    text = DLANG(HOST, NAT_PUBLIC); break;
            case P2P_NAT_FORWARDED: text = DLANG(HOST, NAT_FORWARDED); break;
            case P2P_NAT_MAPPED:    text = DLANG(HOST, NAT_MAPPED); break;
            case P2P_NAT_IPV6:      text = DLANG(HOST, NAT_IPV6); break;
            case P2P_NAT_CGNAT:
                text = DLANG(HOST, NAT_CGNAT);
                r = 255; g = 170; b = 80;
                break;
            default: break;
        }
    }
    djui_text_set_text(sTextNat, text);
    djui_base_set_color(&sTextNat->base, r, g, b, 255);
}

static void djui_panel_host_invite_text_set(void) {
    if (sTextInvite == NULL) { return; }
    char buffer[192] = { 0 };
    char invite[160] = { 0 };
    if (djui_panel_host_invite_build(invite, sizeof(invite))) {
        snprintf(buffer, sizeof(buffer), DLANG(HOST, INVITE), invite);
    } else {
        snprintf(buffer, sizeof(buffer), DLANG(HOST, INVITE_HINT), configP2pPort ? configP2pPort : DEFAULT_PORT);
    }
    djui_text_set_text(sTextInvite, buffer);
    djui_panel_host_nat_text_set();
}

static void djui_panel_host_copy_invite(UNUSED struct DjuiBase* caller) {
    char invite[160] = { 0 };
    if (djui_panel_host_invite_build(invite, sizeof(invite))) {
        SDL_SetClipboardText(invite);
        djui_popup_create(DLANG(HOST, INVITE_COPIED), 3);
    }
}

static bool djui_panel_host_port_valid(void) {
    char* buffer = sInputboxPort->buffer;
    int port = 0;
    while (*buffer != '\0') {
        if (*buffer < '0' || *buffer > '9') { return false; }
        port *= 10;
        port += (*buffer - '0');
        buffer++;
    }
#if __linux__
    return port >= 1024 && port <= 65535;
#else
    return port <= 65535;
#endif
}

static void djui_panel_host_port_text_change(struct DjuiBase* caller) {
    struct DjuiInputbox* sInputboxPort = (struct DjuiInputbox*)caller;
    struct DjuiTheme* theme = gDjuiThemes[configDjuiTheme];
    struct DjuiColor* textColor = &theme->interactables.textColor;
    if (djui_panel_host_port_valid()) {
        djui_inputbox_set_text_color(sInputboxPort, textColor->r, textColor->g, textColor->b, textColor->a);
    } else {
        djui_inputbox_set_text_color(sInputboxPort, 255, 0, 0, 255);
    }
    djui_panel_host_invite_text_set();
}

extern void djui_panel_do_host(bool reconnecting, bool playSound);
static void djui_panel_host_do_host(struct DjuiBase* caller) {
    if (!djui_panel_host_port_valid()) {
        djui_interactable_set_input_focus(&sInputboxPort->base);
        djui_inputbox_select_all(sInputboxPort);
        return;
    }

    // Doesn't let you host if the player limit is not good
    if (configAmountOfPlayers < 1 || configAmountOfPlayers > MAX_PLAYERS) {
        return;
    }

    configP2pPort = atoi(sInputboxPort->buffer);

    // P2P phase 9: обнаружение NAT до решения о предупреждении (идемпотентно)
    if (gNetworkType != NT_HOST) { p2p_nat_ensure_detected(); }

    if (gNetworkType == NT_HOST) {
        network_rehost_begin();
    } else if (configAmountOfPlayers == 1 || configHideNatWarning || configP2pRelay[0] != '\0') {
        network_reset_reconnect_and_rehost();
        djui_panel_do_host(false, true);
    } else {
        djui_panel_host_message_create(caller);
    }
}

void djui_panel_host_create(struct DjuiBase* caller) {
    struct DjuiBase* defaultBase = NULL;
    struct DjuiThreePanel* panel = djui_panel_menu_create(
        (gNetworkType == NT_HOST) ? DLANG(HOST, SERVER_TITLE) : DLANG(HOST, HOST_TITLE),
        false);
    struct DjuiBase* body = djui_three_panel_get_body(panel);
    {
        struct DjuiRect* rect1 = djui_rect_container_create(body, 128); // порт + инвайт + NAT + копирование (фазы 6/9)
        {
            sRectPort = djui_rect_container_create(&rect1->base, 32);
            djui_base_set_location(&sRectPort->base, 0, 0);
            {
                struct DjuiText* text1 = djui_text_create(&sRectPort->base, DLANG(HOST, PORT));
                djui_base_set_size_type(&text1->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
                djui_base_set_color(&text1->base, 220, 220, 220, 255);
                djui_base_set_size(&text1->base, 0.585f, 64);
                djui_base_set_alignment(&text1->base, DJUI_HALIGN_LEFT, DJUI_VALIGN_TOP);
                djui_text_set_drop_shadow(text1, 64, 64, 64, 100);
                if (gNetworkType == NT_HOST) {
                    djui_base_set_enabled(&text1->base, false);
                }

                sInputboxPort = djui_inputbox_create(&sRectPort->base, 32);
                djui_base_set_size_type(&sInputboxPort->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
                djui_base_set_size(&sInputboxPort->base, 0.45f, 32);
                djui_base_set_alignment(&sInputboxPort->base, DJUI_HALIGN_RIGHT, DJUI_VALIGN_TOP);
                char portString[32] = { 0 };
                snprintf(portString, 32, "%d", configP2pPort);
                djui_inputbox_set_text(sInputboxPort, portString);
                djui_interactable_hook_value_change(&sInputboxPort->base, djui_panel_host_port_text_change);
                if (gNetworkType == NT_HOST) {
                    djui_base_set_enabled(&sInputboxPort->base, false);
                }
            }
            // P2P phase 6: строка инвайта под полем порта
            sTextInvite = djui_text_create(&rect1->base, "");
            djui_base_set_size_type(&sTextInvite->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
            djui_base_set_size(&sTextInvite->base, 1.0f, 32);
            djui_base_set_location(&sTextInvite->base, 0, 32);
            djui_base_set_alignment(&sTextInvite->base, DJUI_HALIGN_LEFT, DJUI_VALIGN_TOP);
            djui_base_set_color(&sTextInvite->base, 180, 180, 180, 255);
            djui_panel_host_invite_text_set();

            sTextNat = djui_text_create(&rect1->base, "");
            djui_base_set_size_type(&sTextNat->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
            djui_base_set_size(&sTextNat->base, 1.0f, 32);
            djui_base_set_location(&sTextNat->base, 0, 64);
            djui_base_set_alignment(&sTextNat->base, DJUI_HALIGN_LEFT, DJUI_VALIGN_TOP);
            djui_base_set_color(&sTextNat->base, 180, 180, 180, 255);
            djui_panel_host_nat_text_set();

            struct DjuiButton* copyButton = djui_button_create(&rect1->base, DLANG(HOST, COPY_INVITE), DJUI_BUTTON_STYLE_NORMAL, djui_panel_host_copy_invite);
            djui_base_set_size_type(&copyButton->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
            djui_base_set_size(&copyButton->base, 0.485f, 32);
            djui_base_set_location(&copyButton->base, 0, 96);
        }

        struct DjuiRect* rect2 = djui_rect_container_create(body, 32);
        {
            struct DjuiText* text1 = djui_text_create(&rect2->base, DLANG(HOST, SAVE_SLOT));
            djui_base_set_size_type(&text1->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
            djui_base_set_color(&text1->base, 220, 220, 220, 255);
            djui_base_set_size(&text1->base, 0.585f, 64);
            djui_base_set_alignment(&text1->base, DJUI_HALIGN_LEFT, DJUI_VALIGN_TOP);
            djui_text_set_drop_shadow(text1, 64, 64, 64, 100);

            char starString[64] = { 0 };
            snprintf(starString, 64, "%c x%d - %s", '~' + 1, save_file_get_total_star_count(configHostSaveSlot - 1, 0, 24), configSaveNames[configHostSaveSlot - 1]);
            struct DjuiButton* button1 = djui_button_create(&rect2->base, starString, DJUI_BUTTON_STYLE_NORMAL, djui_panel_host_save_create);
            djui_base_set_size(&button1->base, 0.45f, 32);
            djui_base_set_alignment(&button1->base, DJUI_HALIGN_RIGHT, DJUI_VALIGN_TOP);
        }

        djui_button_create(body, DLANG(HOST, SETTINGS), DJUI_BUTTON_STYLE_NORMAL, djui_panel_host_settings_create);
        djui_button_create(body, DLANG(HOST, MODS), DJUI_BUTTON_STYLE_NORMAL, djui_panel_host_mods_create);

        struct DjuiRect* rect3 = djui_rect_container_create(body, 64);
        {
            struct DjuiButton* button1 = djui_button_create(&rect3->base, (gNetworkType == NT_HOST) ? DLANG(MENU, CANCEL) : DLANG(MENU, BACK), DJUI_BUTTON_STYLE_BACK, djui_panel_menu_back);
            djui_base_set_size(&button1->base, 0.485f, 64);
            djui_base_set_alignment(&button1->base, DJUI_HALIGN_LEFT, DJUI_VALIGN_TOP);

            struct DjuiButton* button2 = djui_button_create(&rect3->base, (gNetworkType == NT_HOST) ? DLANG(HOST, APPLY) : DLANG(HOST, HOST), DJUI_BUTTON_STYLE_NORMAL, djui_panel_host_do_host);
            djui_base_set_size(&button2->base, 0.485f, 64);
            djui_base_set_alignment(&button2->base, DJUI_HALIGN_RIGHT, DJUI_VALIGN_TOP);

            defaultBase = (gNetworkType == NT_HOST)
                        ? &button1->base
                        : &button2->base;
        }

        if (gUpdateMessage) {
            struct DjuiText* message = djui_text_create(&panel->base, DLANG(NOTIF, UPDATE_AVAILABLE));
            djui_base_set_size_type(&message->base, DJUI_SVT_RELATIVE, DJUI_SVT_ABSOLUTE);
            djui_base_set_size(&message->base, 1.0f, 1.0f);
            djui_base_set_color(&message->base, 255, 255, 160, 255);
            djui_text_set_alignment(message, DJUI_HALIGN_CENTER, DJUI_VALIGN_BOTTOM);
        }
    }

    djui_panel_add(caller, panel, defaultBase);
}
