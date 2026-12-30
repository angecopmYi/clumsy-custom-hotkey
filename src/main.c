#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <Windows.h>
#include "iup.h"
#include "common.h"

// ! the order decides which module get processed first
Module* modules[MODULE_CNT] = {
    &lagModule,
    &dropModule,
    &throttleModule,
    &dupModule,
    &oodModule,
    &tamperModule,
    &resetModule,
	&bandwidthModule,
};

volatile short sendState = SEND_STATUS_NONE;

// global iup handlers
static Ihandle *dialog, *topFrame, *bottomFrame; 
static Ihandle *statusLabel;
static Ihandle *filterText, *filterButton;
Ihandle *filterSelectList;
// customizable global hotkey to toggle capturing (Start/Stop)
#define HOTKEY_ID_TOGGLE 1
#define HOTKEY_DEFAULT_TEXT "Ctrl+Alt+C"
static Ihandle *hotkeyText, *hotkeyButton;
static HWND dialogHwnd = NULL;
static WNDPROC origDialogWndProc = NULL;
static BOOL capturing = FALSE;        // TRUE while WinDivert is capturing
static BOOL hotkeyRegistered = FALSE; // TRUE while our hotkey is registered
static UINT hotkeyMods = MOD_CONTROL | MOD_ALT;
static UINT hotkeyVk = 'C';
static char hotkeyString[64] = HOTKEY_DEFAULT_TEXT;
// timer to update icons
static Ihandle *stateIcon;
static Ihandle *timer;
static Ihandle *timeout = NULL;

void showStatus(const char *line);
static int uiOnDialogShow(Ihandle *ih, int state);
static int uiStopCb(Ihandle *ih);
static int uiStartCb(Ihandle *ih);
static int uiSetHotkeyCb(Ihandle *ih);
static int uiTimerCb(Ihandle *ih);
static int uiTimeoutCb(Ihandle *ih);
static int uiListSelectCb(Ihandle *ih, char *text, int item, int state);
static int uiFilterTextCb(Ihandle *ih);
static void uiSetupModule(Module *module, Ihandle *parent);

// serializing config files using a stupid custom format
#define CONFIG_FILE "config.txt"
#define CONFIG_MAX_RECORDS 64
#define CONFIG_BUF_SIZE 4096
typedef struct {
    char* filterName;
    char* filterValue;
} filterRecord;
UINT filtersSize;
filterRecord filters[CONFIG_MAX_RECORDS] = {0};
char configBuf[CONFIG_BUF_SIZE+2]; // add some padding to write \n
BOOL parameterized = 0; // parameterized flag, means reading args from command line

// ---- customizable global hotkey: Start/Stop capturing from anywhere ----

// trim spaces/tabs in place, return pointer to first non-space char.
static char *trimToken(char *s) {
    char *end;
    while (*s == ' ' || *s == '\t') ++s;
    end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
    return s;
}

// is this config record name the "hotkey" setting (ignoring surrounding spaces)?
static BOOL isHotkeyRecord(const char *name) {
    while (*name == ' ' || *name == '\t') ++name;
    if (_strnicmp(name, "hotkey", 6) != 0) return FALSE;
    name += 6;
    while (*name == ' ' || *name == '\t') ++name;
    return *name == '\0';
}

// parse "Ctrl+Alt+C" style text into RegisterHotKey modifiers + virtual key.
// at least one modifier (Ctrl/Alt/Shift/Win) is required, otherwise the key
// would hijack normal typing.
static BOOL parseHotkeyString(const char *str, UINT *mods, UINT *vk) {
    char buf[64];
    char *token;
    UINT m = 0;
    UINT v = 0;
    int hasKey = 0;
    if (!str || !*str || !mods || !vk) return FALSE;
    strncpy(buf, str, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    token = strtok(buf, "+");
    while (token) {
        char *t = trimToken(token);
        if (_stricmp(t, "ctrl") == 0 || _stricmp(t, "control") == 0) {
            m |= MOD_CONTROL;
        } else if (_stricmp(t, "alt") == 0) {
            m |= MOD_ALT;
        } else if (_stricmp(t, "shift") == 0) {
            m |= MOD_SHIFT;
        } else if (_stricmp(t, "win") == 0 || _stricmp(t, "windows") == 0) {
            m |= MOD_WIN;
        } else if (!hasKey) {
            // the one non-modifier token is the key
            if (strlen(t) == 1 && isalnum((unsigned char)t[0])) {
                v = (UINT)toupper((unsigned char)t[0]);
                hasKey = 1;
            } else if ((t[0] == 'F' || t[0] == 'f') && isdigit((unsigned char)t[1])) {
                int n = atoi(t + 1);
                char check[8];
                sprintf(check, "F%d", n);
                if (n >= 1 && n <= 24 && _stricmp(t, check) == 0) {
                    v = (UINT)(VK_F1 + n - 1);
                    hasKey = 1;
                } else {
                    return FALSE;
                }
            } else if (_stricmp(t, "space") == 0) {
                v = VK_SPACE; hasKey = 1;
            } else if (_stricmp(t, "tab") == 0) {
                v = VK_TAB; hasKey = 1;
            } else if (_stricmp(t, "enter") == 0) {
                v = VK_RETURN; hasKey = 1;
            } else if (_stricmp(t, "esc") == 0 || _stricmp(t, "escape") == 0) {
                v = VK_ESCAPE; hasKey = 1;
            } else if (_stricmp(t, "up") == 0) {
                v = VK_UP; hasKey = 1;
            } else if (_stricmp(t, "down") == 0) {
                v = VK_DOWN; hasKey = 1;
            } else if (_stricmp(t, "left") == 0) {
                v = VK_LEFT; hasKey = 1;
            } else if (_stricmp(t, "right") == 0) {
                v = VK_RIGHT; hasKey = 1;
            } else if (_stricmp(t, "home") == 0) {
                v = VK_HOME; hasKey = 1;
            } else if (_stricmp(t, "end") == 0) {
                v = VK_END; hasKey = 1;
            } else if (_stricmp(t, "pgup") == 0 || _stricmp(t, "pageup") == 0) {
                v = VK_PRIOR; hasKey = 1;
            } else if (_stricmp(t, "pgdn") == 0 || _stricmp(t, "pagedown") == 0) {
                v = VK_NEXT; hasKey = 1;
            } else if (_stricmp(t, "insert") == 0) {
                v = VK_INSERT; hasKey = 1;
            } else if (_stricmp(t, "delete") == 0) {
                v = VK_DELETE; hasKey = 1;
            } else if (_stricmp(t, "backspace") == 0) {
                v = VK_BACK; hasKey = 1;
            } else {
                return FALSE;
            }
        } else {
            return FALSE; // more than one key
        }
        token = strtok(NULL, "+");
    }
    if (m == 0 || !hasKey) return FALSE;
    *mods = m;
    *vk = v;
    return TRUE;
}

// format modifiers + virtual key back to "Ctrl+Alt+C" style text.
static void formatHotkeyString(UINT mods, UINT vk, char *buf, size_t bufSize) {
    char keyName[16];
    size_t len = 0;
    if (vk >= 'A' && vk <= 'Z') {
        keyName[0] = (char)vk; keyName[1] = '\0';
    } else if (vk >= '0' && vk <= '9') {
        keyName[0] = (char)vk; keyName[1] = '\0';
    } else if (vk >= VK_F1 && vk <= VK_F24) {
        sprintf(keyName, "F%d", vk - VK_F1 + 1);
    } else if (vk == VK_SPACE) {
        strcpy(keyName, "Space");
    } else if (vk == VK_TAB) {
        strcpy(keyName, "Tab");
    } else if (vk == VK_RETURN) {
        strcpy(keyName, "Enter");
    } else if (vk == VK_ESCAPE) {
        strcpy(keyName, "Esc");
    } else if (vk == VK_UP) {
        strcpy(keyName, "Up");
    } else if (vk == VK_DOWN) {
        strcpy(keyName, "Down");
    } else if (vk == VK_LEFT) {
        strcpy(keyName, "Left");
    } else if (vk == VK_RIGHT) {
        strcpy(keyName, "Right");
    } else if (vk == VK_HOME) {
        strcpy(keyName, "Home");
    } else if (vk == VK_END) {
        strcpy(keyName, "End");
    } else if (vk == VK_PRIOR) {
        strcpy(keyName, "PgUp");
    } else if (vk == VK_NEXT) {
        strcpy(keyName, "PgDn");
    } else if (vk == VK_INSERT) {
        strcpy(keyName, "Insert");
    } else if (vk == VK_DELETE) {
        strcpy(keyName, "Delete");
    } else if (vk == VK_BACK) {
        strcpy(keyName, "Backspace");
    } else {
        sprintf(keyName, "VK%u", vk);
    }
    buf[0] = '\0';
    if (mods & MOD_CONTROL) len += (size_t)snprintf(buf + len, bufSize - len, "Ctrl+");
    if (mods & MOD_ALT) len += (size_t)snprintf(buf + len, bufSize - len, "Alt+");
    if (mods & MOD_SHIFT) len += (size_t)snprintf(buf + len, bufSize - len, "Shift+");
    if (mods & MOD_WIN) len += (size_t)snprintf(buf + len, bufSize - len, "Win+");
    if (len < bufSize) snprintf(buf + len, bufSize - len, "%s", keyName);
}

// save the hotkey back to config.txt next to the exe.
// only the "hotkey:" line is replaced (or appended); every other line,
// including comments and filter presets, is left untouched.
static void saveHotkeyToConfig(const char *hotkeyStr) {
    char path[MSG_BUFSIZE];
    char *p;
    FILE *f;
    static char fileBuf[8192];
    static char outBuf[8192];
    size_t len = 0, outLen = 0;
    int found = 0;
    char *cur;

    GetModuleFileName(NULL, path, MSG_BUFSIZE);
    p = strrchr(path, '\\');
    if (p == NULL) p = strrchr(path, '/');
    strcpy(p + 1, CONFIG_FILE);

    fileBuf[0] = '\0';
    f = fopen(path, "r");
    if (f) {
        len = fread(fileBuf, 1, sizeof(fileBuf) - 1, f);
        fclose(f);
        if (len == sizeof(fileBuf) - 1) {
            // config is bigger than our buffer; don't risk clobbering it
            showStatus("Config file is too large, hotkey was not saved.");
            return;
        }
        fileBuf[len] = '\0';
    }

    outBuf[0] = '\0';
    cur = fileBuf;
    while (cur < fileBuf + len) {
        char *eol = strchr(cur, '\n');
        size_t lineLen = eol ? (size_t)(eol - cur + 1) : strlen(cur);
        char *s = cur;
        while (s < cur + lineLen && (*s == ' ' || *s == '\t')) ++s;
        if (_strnicmp(s, "hotkey", 6) == 0) {
            const char *t = s + 6;
            while (t < cur + lineLen && (*t == ' ' || *t == '\t')) ++t;
            if (t < cur + lineLen && *t == ':') {
                outLen += (size_t)snprintf(outBuf + outLen, sizeof(outBuf) - outLen, "hotkey: %s\n", hotkeyStr);
                found = 1;
                cur += lineLen;
                continue;
            }
        }
        if (outLen + lineLen < sizeof(outBuf)) {
            memcpy(outBuf + outLen, cur, lineLen);
            outLen += lineLen;
            outBuf[outLen] = '\0';
        }
        cur += lineLen;
    }
    if (!found) {
        outLen += (size_t)snprintf(outBuf + outLen, sizeof(outBuf) - outLen, "hotkey: %s\n", hotkeyStr);
    }
    if (outLen >= sizeof(outBuf)) outLen = sizeof(outBuf) - 1;
    f = fopen(path, "w");
    if (f) {
        fwrite(outBuf, 1, outLen, f);
        fclose(f);
    }
}

// toggle capturing, same as clicking the Start/Stop button.
static void uiToggleCapture(void) {
    if (capturing) {
        uiStopCb(filterButton);
    } else {
        uiStartCb(filterButton);
    }
}

// IUP owns the dialog window proc, so subclass it to receive WM_HOTKEY
// and forward everything else to the original proc.
static LRESULT CALLBACK dialogWndProcHook(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_HOTKEY && wParam == HOTKEY_ID_TOGGLE) {
        uiToggleCapture();
        return 0;
    }
    return CallWindowProc(origDialogWndProc, hWnd, msg, wParam, lParam);
}

// "Set" button next to the hotkey text field: parse, register, save.
static int uiSetHotkeyCb(Ihandle *ih) {
    char text[64];
    char formatted[64];
    char msg[MSG_BUFSIZE];
    UINT newMods, newVk;
    UNREFERENCED_PARAMETER(ih);
    strncpy(text, IupGetAttribute(hotkeyText, "VALUE"), sizeof(text) - 1);
    text[sizeof(text) - 1] = '\0';
    if (!parseHotkeyString(text, &newMods, &newVk)) {
        showStatus("Invalid hotkey. Use e.g. Ctrl+Alt+C (at least one of Ctrl/Alt/Shift/Win plus a key).");
        IupSetAttribute(hotkeyText, "VALUE", hotkeyString);
        return IUP_DEFAULT;
    }
    if (dialogHwnd && hotkeyRegistered) {
        UnregisterHotKey(dialogHwnd, HOTKEY_ID_TOGGLE);
        hotkeyRegistered = FALSE;
    }
    if (dialogHwnd && !RegisterHotKey(dialogHwnd, HOTKEY_ID_TOGGLE, newMods, newVk)) {
        // restore the old hotkey so the toggle keeps working
        if (RegisterHotKey(dialogHwnd, HOTKEY_ID_TOGGLE, hotkeyMods, hotkeyVk)) {
            hotkeyRegistered = TRUE;
        }
        formatHotkeyString(newMods, newVk, formatted, sizeof(formatted));
        sprintf(msg, "Hotkey %s is already in use by another program. Keeping %s.", formatted, hotkeyString);
        showStatus(msg);
        IupSetAttribute(hotkeyText, "VALUE", hotkeyString);
        return IUP_DEFAULT;
    }
    hotkeyRegistered = TRUE;
    hotkeyMods = newMods;
    hotkeyVk = newVk;
    formatHotkeyString(newMods, newVk, formatted, sizeof(formatted));
    strcpy(hotkeyString, formatted);
    IupSetAttribute(hotkeyText, "VALUE", hotkeyString);
    saveHotkeyToConfig(hotkeyString);
    showStatus("Hotkey set. Press it anytime to start/stop capturing.");
    return IUP_DEFAULT;
}

// loading up filters and fill in
void loadConfig() {
    char path[MSG_BUFSIZE];
    char *p;
    FILE *f;
    GetModuleFileName(NULL, path, MSG_BUFSIZE);
    LOG("Executable path: %s", path);
    p = strrchr(path, '\\');
    if (p == NULL) p = strrchr(path, '/'); // holy shit
    strcpy(p+1, CONFIG_FILE);
    LOG("Config path: %s", path);
    f = fopen(path, "r");
    if (f) {
        size_t len;
        char *current, *last;
        len = fread(configBuf, sizeof(char), CONFIG_BUF_SIZE, f);
        if (len == CONFIG_BUF_SIZE) {
            LOG("Config file is larger than %d bytes, get truncated.", CONFIG_BUF_SIZE);
        }
        // always patch in a newline at the end to ease parsing
        configBuf[len] = '\n';
        configBuf[len+1] = '\0';

        // parse out the kv pairs. isn't quite safe
        filtersSize = 0;
        last = current = configBuf;
        do {
            // eat up empty lines
EAT_SPACE:  while (isspace(*current)) { ++current; }
            if (*current == '#') {
                current = strchr(current, '\n');
                if (!current) break;
                current = current + 1;
                goto EAT_SPACE;
            }

            // now we can start
            last = current;
            current = strchr(last, ':');
            if (!current) break;
            *current = '\0';
            filters[filtersSize].filterName = last;
            current += 1;
            while (isspace(*current)) { ++current; } // eat potential space after :
            last = current;
            current = strchr(last, '\n');
            if (!current) break;
            filters[filtersSize].filterValue = last;
            *current = '\0';
            if (*(current-1) == '\r') *(current-1) = 0;
            // "hotkey:" is a setting, not a filter preset: keep it out of the list
            if (isHotkeyRecord(filters[filtersSize].filterName)) {
                strncpy(hotkeyString, filters[filtersSize].filterValue, sizeof(hotkeyString) - 1);
                hotkeyString[sizeof(hotkeyString) - 1] = '\0';
                last = current = current + 1;
                continue;
            }
            last = current = current + 1;
            ++filtersSize;
        } while (last && last - configBuf < CONFIG_BUF_SIZE);
        LOG("Loaded %u records.", filtersSize);
    }

    if (!f || filtersSize == 0)
    {
        LOG("Failed to load from config. Fill in a simple one.");
        // config is missing or ill-formed. fill in some simple ones
        filters[filtersSize].filterName = "loopback packets";
        filters[filtersSize].filterValue = "outbound and ip.DstAddr >= 127.0.0.1 and ip.DstAddr <= 127.255.255.255";
        filtersSize = 1;
    }
}

void init(int argc, char* argv[]) {
    UINT ix;
    Ihandle *topVbox, *bottomVbox, *dialogVBox, *controlHbox, *hotkeyHbox;
    Ihandle *noneIcon, *doingIcon, *errorIcon;
    char* arg_value = NULL;

    // fill in config
    loadConfig();

    // apply saved hotkey (or the default when config has none / is invalid)
    if (!parseHotkeyString(hotkeyString, &hotkeyMods, &hotkeyVk)) {
        parseHotkeyString(HOTKEY_DEFAULT_TEXT, &hotkeyMods, &hotkeyVk);
        strcpy(hotkeyString, HOTKEY_DEFAULT_TEXT);
    }

    // iup inits
    IupOpen(&argc, &argv);

    // this is so easy to get wrong so it's pretty worth noting in the program
    statusLabel = IupLabel("NOTICE: When capturing localhost (loopback) packets, you CAN'T include inbound criteria.\n"
        "Filters like 'udp' need to be 'udp and outbound' to work. See readme for more info.");
    IupSetAttribute(statusLabel, "EXPAND", "HORIZONTAL");
    IupSetAttribute(statusLabel, "PADDING", "8x8");

    topFrame = IupFrame(
        topVbox = IupVbox(
            filterText = IupText(NULL),
            controlHbox = IupHbox(
                stateIcon = IupLabel(NULL),
                filterButton = IupButton("Start", NULL),
                IupFill(),
                IupLabel("Presets:  "),
                filterSelectList = IupList(NULL),
                NULL
            ),
            hotkeyHbox = IupHbox(
                IupLabel("Toggle Hotkey:"),
                hotkeyText = IupText(NULL),
                hotkeyButton = IupButton("Set", NULL),
                NULL
            ),
            NULL
        )
    );

    // parse arguments and set globals *before* setting up UI.
    // arguments can be read and set after callbacks are setup
    // FIXME as Release is built as WindowedApp, stdout/stderr won't show
    LOG("argc: %d", argc);
    if (argc > 1) {
        if (!parseArgs(argc, argv)) {
            fprintf(stderr, "invalid argument count. ensure you're using options as \"--drop on\"");
            exit(-1); // fail fast.
        }
        parameterized = 1;
    }

    IupSetAttribute(topFrame, "TITLE", "Filtering");
    IupSetAttribute(topFrame, "EXPAND", "HORIZONTAL");
    IupSetAttribute(filterText, "EXPAND", "HORIZONTAL");
    IupSetCallback(filterText, "VALUECHANGED_CB", (Icallback)uiFilterTextCb);
    IupSetAttribute(filterButton, "PADDING", "8x");
    IupSetCallback(filterButton, "ACTION", uiStartCb);
    IupSetAttribute(topVbox, "NCMARGIN", "4x4");
    IupSetAttribute(topVbox, "NCGAP", "4x2");
    IupSetAttribute(controlHbox, "ALIGNMENT", "ACENTER");

    // hotkey row: show current hotkey and allow changing it
    IupSetAttribute(hotkeyText, "VALUE", hotkeyString);
    IupSetAttribute(hotkeyText, "SIZE", "120x");
    IupSetAttribute(hotkeyText, "TIP", "Global hotkey to start/stop capturing, e.g. Ctrl+Alt+C");
    IupSetCallback(hotkeyButton, "ACTION", (Icallback)uiSetHotkeyCb);
    IupSetAttribute(hotkeyHbox, "ALIGNMENT", "ACENTER");
    IupSetAttribute(hotkeyHbox, "NCGAP", "4");

    // setup state icon
    IupSetAttribute(stateIcon, "IMAGE", "none_icon");
    IupSetAttribute(stateIcon, "PADDING", "4x");

    // fill in options and setup callback
    IupSetAttribute(filterSelectList, "VISIBLECOLUMNS", "24");
    IupSetAttribute(filterSelectList, "DROPDOWN", "YES");
    for (ix = 0; ix < filtersSize; ++ix) {
        char ixBuf[4];
        sprintf(ixBuf, "%d", ix+1); // ! staring from 1, following lua indexing
        IupStoreAttribute(filterSelectList, ixBuf, filters[ix].filterName);
    }
    IupSetAttribute(filterSelectList, "VALUE", "1");
    IupSetCallback(filterSelectList, "ACTION", (Icallback)uiListSelectCb);
    // set filter text value since the callback won't take effect before main loop starts
    IupSetAttribute(filterText, "VALUE", filters[0].filterValue);

    // functionalities frame 
    bottomFrame = IupFrame(
        bottomVbox = IupVbox(
            NULL
        )
    );
    IupSetAttribute(bottomFrame, "TITLE", "Functions");
    IupSetAttribute(bottomVbox, "NCMARGIN", "4x4");
    IupSetAttribute(bottomVbox, "NCGAP", "4x2");

    // create icons
    noneIcon = IupImage(8, 8, icon8x8);
    doingIcon = IupImage(8, 8, icon8x8);
    errorIcon = IupImage(8, 8, icon8x8);
    IupSetAttribute(noneIcon, "0", "BGCOLOR");
    IupSetAttribute(noneIcon, "1", "224 224 224");
    IupSetAttribute(doingIcon, "0", "BGCOLOR");
    IupSetAttribute(doingIcon, "1", "109 170 44");
    IupSetAttribute(errorIcon, "0", "BGCOLOR");
    IupSetAttribute(errorIcon, "1", "208 70 72");
    IupSetHandle("none_icon", noneIcon);
    IupSetHandle("doing_icon", doingIcon);
    IupSetHandle("error_icon", errorIcon);

    // setup module uis
    for (ix = 0; ix < MODULE_CNT; ++ix) {
        uiSetupModule(*(modules+ix), bottomVbox);
    }

    // dialog
    dialog = IupDialog(
        dialogVBox = IupVbox(
            topFrame,
            bottomFrame,
            statusLabel,
            NULL
        )
    );

    IupSetAttribute(dialog, "TITLE", "clumsy " CLUMSY_VERSION);
    IupSetAttribute(dialog, "SIZE", "480x"); // add padding manually to width
    IupSetAttribute(dialog, "RESIZE", "NO");
    IupSetCallback(dialog, "SHOW_CB", (Icallback)uiOnDialogShow);


    // global layout settings to affect childrens
    IupSetAttribute(dialogVBox, "ALIGNMENT", "ACENTER");
    IupSetAttribute(dialogVBox, "NCMARGIN", "4x4");
    IupSetAttribute(dialogVBox, "NCGAP", "4x2");

    // setup timer
    timer = IupTimer();
    IupSetAttribute(timer, "TIME", STR(ICON_UPDATE_MS));
    IupSetCallback(timer, "ACTION_CB", uiTimerCb);

    // setup timeout of program
    arg_value = IupGetGlobal("timeout");
    if(arg_value != NULL)
    {
        char valueBuf[16];
        sprintf(valueBuf, "%s000", arg_value);  // convert from seconds to milliseconds

        timeout = IupTimer();
        IupStoreAttribute(timeout, "TIME", valueBuf);
        IupSetCallback(timeout, "ACTION_CB", uiTimeoutCb);
        IupSetAttribute(timeout, "RUN", "YES");
    }
}

void startup() {
    // initialize seed
    srand((unsigned int)time(NULL));

    // kickoff event loops
    IupShowXY(dialog, IUP_CENTER, IUP_CENTER);
    IupMainLoop();
    // ! main loop won't return until program exit
}

void cleanup() {
    // give the global hotkey back (Windows would do it on exit anyway)
    if (hotkeyRegistered && dialogHwnd) {
        UnregisterHotKey(dialogHwnd, HOTKEY_ID_TOGGLE);
        hotkeyRegistered = FALSE;
    }

    IupDestroy(timer);
    if (timeout) {
        IupDestroy(timeout);
    }

    IupClose();
    endTimePeriod(); // try close if not closing
}

// ui logics
void showStatus(const char *line) {
    IupStoreAttribute(statusLabel, "TITLE", line); 
}

// in fact only 32bit binary would run on 64 bit os
// if this happens pop out message box and exit
static BOOL check32RunningOn64(HWND hWnd) {
    BOOL is64ret;
    // consider IsWow64Process return value
    if (IsWow64Process(GetCurrentProcess(), &is64ret) && is64ret) {
        MessageBox(hWnd, (LPCSTR)"You're running 32bit clumsy on 64bit Windows, which wouldn't work. Please use the 64bit clumsy version.",
            (LPCSTR)"Aborting", MB_OK);
        return TRUE;
    }
    return FALSE;
}

static BOOL checkIsRunning() {
    //It will be closed and destroyed when programm terminates (according to MSDN).
    HANDLE hStartEvent = CreateEventW(NULL, FALSE, FALSE, L"Global\\CLUMSY_IS_RUNNING_EVENT_NAME");

    if (hStartEvent == NULL)
        return TRUE;

    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hStartEvent);
        hStartEvent = NULL;
        return TRUE;
    }

    return FALSE;
}


static int uiOnDialogShow(Ihandle *ih, int state) {
    // only need to process on show
    HWND hWnd;
    BOOL exit;
    HICON icon;
    HINSTANCE hInstance;
    if (state != IUP_SHOW) return IUP_DEFAULT;
    hWnd = (HWND)IupGetAttribute(ih, "HWND");
    hInstance = GetModuleHandle(NULL);

    // set application icon
    icon = LoadIcon(hInstance, "CLUMSY_ICON");
    SendMessage(hWnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
    SendMessage(hWnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);

    // install the global toggle hotkey: subclass the dialog so WM_HOTKEY
    // reaches us, then register the saved (or default) hotkey
    dialogHwnd = hWnd;
    if (!origDialogWndProc) {
        origDialogWndProc = (WNDPROC)SetWindowLongPtr(hWnd, GWLP_WNDPROC, (LONG_PTR)dialogWndProcHook);
    }
    if (RegisterHotKey(hWnd, HOTKEY_ID_TOGGLE, hotkeyMods, hotkeyVk)) {
        hotkeyRegistered = TRUE;
    } else {
        showStatus("Hotkey is already in use by another program. Pick another hotkey below.");
    }

    exit = checkIsRunning();
    if (exit) {
        MessageBox(hWnd, (LPCSTR)"Theres' already an instance of clumsy running.",
            (LPCSTR)"Aborting", MB_OK);
        return IUP_CLOSE;
    }

#ifdef _WIN32
    exit = check32RunningOn64(hWnd);
    if (exit) {
        return IUP_CLOSE;
    }
#endif

    // try elevate and decides whether to exit
    exit = tryElevate(hWnd, parameterized);

    if (!exit && parameterized) {
        setFromParameter(filterText, "VALUE", "filter");
        LOG("is parameterized, start filtering upon execution.");
        uiStartCb(filterButton);
    }

    return exit ? IUP_CLOSE : IUP_DEFAULT;
}

static int uiStartCb(Ihandle *ih) {
    char buf[MSG_BUFSIZE];
    UNREFERENCED_PARAMETER(ih);
    if (divertStart(IupGetAttribute(filterText, "VALUE"), buf) == 0) {
        showStatus(buf);
        return IUP_DEFAULT;
    }

    // successfully started
    showStatus("Started filtering. Enable functionalities to take effect.");
    IupSetAttribute(filterText, "ACTIVE", "NO");
    IupSetAttribute(filterButton, "TITLE", "Stop");
    IupSetCallback(filterButton, "ACTION", uiStopCb);
    IupSetAttribute(timer, "RUN", "YES");
    capturing = TRUE;

    return IUP_DEFAULT;
}

static int uiStopCb(Ihandle *ih) {
    int ix;
    UNREFERENCED_PARAMETER(ih);
    
    // try stopping
    IupSetAttribute(filterButton, "ACTIVE", "NO");
    IupFlush(); // flush to show disabled state
    divertStop();

    IupSetAttribute(filterText, "ACTIVE", "YES");
    IupSetAttribute(filterButton, "TITLE", "Start");
    IupSetAttribute(filterButton, "ACTIVE", "YES");
    IupSetCallback(filterButton, "ACTION", uiStartCb);

    // stop timer and clean up icons
    IupSetAttribute(timer, "RUN", "NO");
    for (ix = 0; ix < MODULE_CNT; ++ix) {
        modules[ix]->processTriggered = 0; // use = here since is threads already stopped
        IupSetAttribute(modules[ix]->iconHandle, "IMAGE", "none_icon");
    }
    sendState = SEND_STATUS_NONE;
    capturing = FALSE;
    IupSetAttribute(stateIcon, "IMAGE", "none_icon");

    showStatus("Stopped. To begin again, edit criteria and click Start.");
    return IUP_DEFAULT;
}

static int uiToggleControls(Ihandle *ih, int state) {
    Ihandle *controls = (Ihandle*)IupGetAttribute(ih, CONTROLS_HANDLE);
    short *target = (short*)IupGetAttribute(ih, SYNCED_VALUE);
    int controlsActive = IupGetInt(controls, "ACTIVE");
    if (controlsActive && !state) {
        IupSetAttribute(controls, "ACTIVE", "NO");
        InterlockedExchange16(target, I2S(state));
    } else if (!controlsActive && state) {
        IupSetAttribute(controls, "ACTIVE", "YES");
        InterlockedExchange16(target, I2S(state));
    }

    return IUP_DEFAULT;
}

static int uiTimerCb(Ihandle *ih) {
    int ix;
    UNREFERENCED_PARAMETER(ih);
    for (ix = 0; ix < MODULE_CNT; ++ix) {
        if (modules[ix]->processTriggered) {
            IupSetAttribute(modules[ix]->iconHandle, "IMAGE", "doing_icon");
            InterlockedAnd16(&(modules[ix]->processTriggered), 0);
        } else {
            IupSetAttribute(modules[ix]->iconHandle, "IMAGE", "none_icon");
        }
    }

    // update global send status icon
    switch (sendState)
    {
    case SEND_STATUS_NONE:
        IupSetAttribute(stateIcon, "IMAGE", "none_icon");
        break;
    case SEND_STATUS_SEND:
        IupSetAttribute(stateIcon, "IMAGE", "doing_icon");
        InterlockedAnd16(&sendState, SEND_STATUS_NONE);
        break;
    case SEND_STATUS_FAIL:
        IupSetAttribute(stateIcon, "IMAGE", "error_icon");
        InterlockedAnd16(&sendState, SEND_STATUS_NONE);
        break;
    }

    return IUP_DEFAULT;
}

static int uiTimeoutCb(Ihandle *ih) {
    UNREFERENCED_PARAMETER(ih);
    return IUP_CLOSE;
 }

static int uiListSelectCb(Ihandle *ih, char *text, int item, int state) {
    UNREFERENCED_PARAMETER(text);
    UNREFERENCED_PARAMETER(ih);
    if (state == 1) {
        IupSetAttribute(filterText, "VALUE", filters[item-1].filterValue);
    }
    return IUP_DEFAULT;
}

static int uiFilterTextCb(Ihandle *ih)  {
    UNREFERENCED_PARAMETER(ih);
    // unselect list
    IupSetAttribute(filterSelectList, "VALUE", "0");
    return IUP_DEFAULT;
}

static void uiSetupModule(Module *module, Ihandle *parent) {
    Ihandle *groupBox, *toggle, *controls, *icon;
    groupBox = IupHbox(
        icon = IupLabel(NULL),
        toggle = IupToggle(module->displayName, NULL),
        IupFill(),
        controls = module->setupUIFunc(),
        NULL
    );
    IupSetAttribute(groupBox, "EXPAND", "HORIZONTAL");
    IupSetAttribute(groupBox, "ALIGNMENT", "ACENTER");
    IupSetAttribute(controls, "ALIGNMENT", "ACENTER");
    IupAppend(parent, groupBox);

    // set controls as attribute to toggle and enable toggle callback
    IupSetCallback(toggle, "ACTION", (Icallback)uiToggleControls);
    IupSetAttribute(toggle, CONTROLS_HANDLE, (char*)controls);
    IupSetAttribute(toggle, SYNCED_VALUE, (char*)module->enabledFlag);
    IupSetAttribute(controls, "ACTIVE", "NO"); // startup as inactive
    IupSetAttribute(controls, "NCGAP", "4"); // startup as inactive

    // set default icon
    IupSetAttribute(icon, "IMAGE", "none_icon");
    IupSetAttribute(icon, "PADDING", "4x");
    module->iconHandle = icon;

    // parameterize toggle
    if (parameterized) {
        setFromParameter(toggle, "VALUE", module->shortName);
    }
}

int main(int argc, char* argv[]) {
    LOG("Is Run As Admin: %d", IsRunAsAdmin());
    LOG("Is Elevated: %d", IsElevated());
    init(argc, argv);
    startup();
    cleanup();
    return 0;
}
