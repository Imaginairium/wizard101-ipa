/*
 * Runs when the Wizard101 build of Madeira opens, before Madeira's own code. It puts the launcher where
 * Steam will install Wizard101, chooses it as the program Steam starts there (Madeira's own "Steam
 * starts" setting), and puts Wizard101 in the game list with its controls, so nothing is set up by hand.
 *
 * Once the game is installed, opening the app starts it: the app opens its own link for the game, which is
 * what a Home Screen shortcut to a game does.
 *
 * What Wizard101 does not need is switched off in Madeira's settings file: the other game stores, notices of new
 * Madeira versions (this app gets its own) and the sending of logs to Madeira's team.
 *
 * Whatever is already there stays: other games, a changed Wizard101 entry, changed settings.
 * Only the launcher itself is replaced, when this build brings another one.
 *
 * Built without Apple's SDK (build_ipa.py), so the few functions it uses are declared here.
 */
typedef unsigned long size_t;
typedef struct FILE FILE;
typedef struct { const char *file; void *base; const char *symbol; void *address; } Dl_info;

int dladdr(const void *, Dl_info *);
char *getenv(const char *);
FILE *fopen(const char *, const char *);
size_t fread(void *, size_t, size_t, FILE *), fwrite(const void *, size_t, size_t, FILE *);
int fclose(FILE *), fseek(FILE *, long, int), rename(const char *, const char *), remove(const char *);
int mkdir(const char *, unsigned short);
long ftell(FILE *);
int snprintf(char *, size_t, const char *, ...);
void *malloc(size_t);
void free(void *);
char *strrchr(const char *, int), *strstr(const char *, const char *);
int memcmp(const void *, const void *, size_t);
size_t strlen(const char *);
int atoi(const char *);

typedef const void *CFTypeRef;
extern const CFTypeRef kCFPreferencesCurrentApplication;
extern const char kCFTypeDictionaryKeyCallBacks[], kCFTypeDictionaryValueCallBacks[];
CFTypeRef CFStringCreateWithCString(CFTypeRef, const char *, unsigned int);
CFTypeRef CFPreferencesCopyAppValue(CFTypeRef, CFTypeRef);
void CFPreferencesSetAppValue(CFTypeRef, CFTypeRef, CFTypeRef), CFRelease(CFTypeRef);
unsigned char CFPreferencesAppSynchronize(CFTypeRef), CFDictionaryContainsKey(CFTypeRef, CFTypeRef);
void *CFDictionaryCreateMutable(CFTypeRef, long, const void *, const void *);
void *CFDictionaryCreateMutableCopy(CFTypeRef, long, CFTypeRef);
void CFDictionarySetValue(void *, CFTypeRef, CFTypeRef);
unsigned long CFGetTypeID(CFTypeRef), CFDictionaryGetTypeID(void);
CFTypeRef CFNotificationCenterGetLocalCenter(void);
void CFNotificationCenterAddObserver(CFTypeRef, const void *, void (*)(CFTypeRef, void *, CFTypeRef, const void *, CFTypeRef), CFTypeRef, const void *, long);
long CFPreferencesGetAppIntegerValue(CFTypeRef, CFTypeRef, unsigned char *);
CFTypeRef CFURLCreateWithString(CFTypeRef, CFTypeRef, CFTypeRef);
#define UTF8 0x08000100
#define DELIVER_AT_ONCE 4

void *objc_getClass(const char *), *sel_registerName(const char *);
void objc_msgSend(void);

#define PATH 1024
#define PROGRAM "PlayWizard101.exe"
#define STEAM_APP "799960"
#define DRIVE "Documents/wine/drive_c/"

static char bundle[PATH], home[PATH];

/* The whole file with a 0 after it, or null. */
static char *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    char *data = 0;
    long n;
    if (!f) return 0;
    if (!fseek(f, 0, 2) && (n = ftell(f)) >= 0 && !fseek(f, 0, 0) && (data = malloc((size_t)n + 1))) {
        if (fread(data, 1, (size_t)n, f) != (size_t)n) { free(data); data = 0; }
        else { data[n] = 0; *size = (size_t)n; }
    }
    fclose(f);
    return data;
}

typedef struct { const char *data; size_t size; } Part;

/* Writes beside the file and renames, so a stop half way never leaves a broken one. */
static void write_file(const char *path, const Part *parts, int count)
{
    char temporary[PATH + 8];
    int good = 1;
    FILE *f;
    snprintf(temporary, sizeof temporary, "%s.new", path);
    if (!(f = fopen(temporary, "wb"))) return;
    for (int i = 0; i < count; i++)
        if (parts[i].size && fwrite(parts[i].data, 1, parts[i].size, f) != parts[i].size) good = 0;
    if (fclose(f)) good = 0;
    if (!good || rename(temporary, path)) remove(temporary);
}

static void make_folders(const char *path)
{
    char part[PATH];
    snprintf(part, sizeof part, "%s", path);
    for (char *p = part + strlen(home) + 1; *p; p++)
        if (*p == '/') { *p = 0; mkdir(part, 0755); *p = '/'; }
}

/* Copies a file of ours into the app's data: over an older one if `replace`, else only where there is none. */
static void place(const char *name, const char *target, int replace)
{
    char from[PATH], to[PATH];
    size_t size = 0, old_size = 0;
    char *data, *old;
    snprintf(from, sizeof from, "%s/Wizard101/%s", bundle, name);
    snprintf(to, sizeof to, "%s/%s", home, target);
    if (!(data = read_file(from, &size))) return;
    old = read_file(to, &old_size);
    if (!old || (replace && (old_size != size || memcmp(old, data, size)))) {
        Part whole = {data, size};
        make_folders(to);
        write_file(to, &whole, 1);
    }
    free(old);
    free(data);
}

/* Puts our settings at the start of Madeira's file, once. The last line for a setting counts, so the user's own win. */
static void add_settings(void)
{
    char from[PATH], to[PATH];
    size_t size = 0, old_size = 0, first = 0;
    char *ours, *old;
    snprintf(from, sizeof from, "%s/Wizard101/madeira.cfg", bundle);
    snprintf(to, sizeof to, "%s/Documents/madeira.cfg", home);
    if (!(ours = read_file(from, &size))) return;
    old = read_file(to, &old_size);
    if (!old) place("madeira.cfg", "Documents/madeira.cfg", 0);
    else {
        char mark[80];
        while (ours[first] && ours[first] != '\n' && first < sizeof mark - 1) { mark[first] = ours[first]; first++; }
        mark[first] = 0;
        if (!strstr(old, mark)) {
            Part parts[] = {{ours, size}, {old, old_size}};
            write_file(to, parts, 2);
        }
    }
    free(old);
    free(ours);
}

/* Where the top-level "entries" list of the library starts, after its bracket. */
static char *entries_of(char *json)
{
    int depth = 0;
    for (char *p = json; *p; p++) {
        if (*p == '{' || *p == '[') depth++;
        else if (*p == '}' || *p == ']') depth--;
        else if (*p == '"') {
            char *start = p++;
            while (*p && *p != '"') p += *p == '\\' && p[1] ? 2 : 1;
            if (!*p) return 0;
            if (depth == 1 && p - start == 8 && !memcmp(start, "\"entries", 8)) {
                char *q = p + 1;
                while (*q == ' ' || *q == '\n' || *q == '\r' || *q == '\t' || *q == ':') q++;
                if (*q == '[') return q + 1;
            }
        }
    }
    return 0;
}

/* Whether the library has Steam's Wizard101, whichever way its JSON is spaced. */
static int has_game(const char *json)
{
    static const char field[] = "\"steamAppID\"";
    while ((json = strstr(json, field))) {
        json += sizeof field - 1;
        while (*json == ' ' || *json == ':') json++;
        if (strstr(json, STEAM_APP) == json && (json[6] < '0' || json[6] > '9')) return 1;
    }
    return 0;
}

/* Madeira's "Steam starts" choice for Wizard101 (DockStartProgram.swift), unless one was made before. */
static void choose_program(void)
{
    CFTypeRef key = CFStringCreateWithCString(0, "MadeiraDockStartProgram", UTF8);
    CFTypeRef app = CFStringCreateWithCString(0, STEAM_APP, UTF8), program = CFStringCreateWithCString(0, PROGRAM, UTF8);
    CFTypeRef old = CFPreferencesCopyAppValue(key, kCFPreferencesCurrentApplication);
    int usable = old && CFGetTypeID(old) == CFDictionaryGetTypeID();
    if (!usable || !CFDictionaryContainsKey(old, app)) {
        void *all = usable ? CFDictionaryCreateMutableCopy(0, 0, old)
                           : CFDictionaryCreateMutable(0, 0, kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks);
        CFDictionarySetValue(all, app, program);
        CFPreferencesSetAppValue(key, all, kCFPreferencesCurrentApplication);
        CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
        CFRelease(all);
    }
    if (old) CFRelease(old);
    CFRelease(program);
    CFRelease(app);
    CFRelease(key);
}

static void add_to_library(void)
{
    static const char head[] = "{\"version\":1,\"entries\":[", tail[] = "]}";
    char from[PATH], to[PATH];
    size_t size = 0, old_size = 0;
    char *entry, *old, *at;
    snprintf(from, sizeof from, "%s/Wizard101/entry.json", bundle);
    snprintf(to, sizeof to, "%s/Documents/madeira-library.json", home);
    if (!(entry = read_file(from, &size))) return;
    old = read_file(to, &old_size);
    if (!old) {
        FILE *there = fopen(to, "rb");
        if (there) fclose(there); /* it exists but could not be read: not ours to replace */
        else {
            Part parts[] = {{head, sizeof head - 1}, {entry, size}, {tail, sizeof tail - 1}};
            make_folders(to);
            write_file(to, parts, 3);
        }
    } else if (!has_game(old) && (at = entries_of(old))) {
        char *next = at;
        while (*next == ' ' || *next == '\n' || *next == '\r' || *next == '\t') next++;
        Part parts[] = {{old, (size_t)(at - old)}, {entry, size}, {",", *next != ']'}, {at, old_size - (size_t)(at - old)}};
        write_file(to, parts, 4);
    }
    free(old);
    free(entry);
}

/* Whether Steam's Wizard101 is fully installed, from Steam's own record of it. */
static int installed(void)
{
    char path[PATH];
    size_t size;
    char *record, *flags;
    int whole;
    snprintf(path, sizeof path, "%s/" DRIVE GAME_FOLDER "/../../appmanifest_" STEAM_APP ".acf", home);
    if (!(record = read_file(path, &size))) return 0;
    if ((flags = strstr(record, "\"StateFlags\""))) flags += sizeof "\"StateFlags\"" - 1;
    while (flags && (*flags == ' ' || *flags == '\t' || *flags == '"')) flags++;
    whole = flags && (atoi(flags) & 4);
    free(record);
    return whole;
}

/* The app is on screen for the first time since it was opened. Not before its own setup was gone through. */
static void opened(CFTypeRef center, void *us, CFTypeRef name, const void *object, CFTypeRef info)
{
    static int done;
    CFTypeRef key, text, url;
    unsigned char there = 0;
    void *application;
    (void)center; (void)us; (void)name; (void)object; (void)info;
    if (done++) return;
    key = CFStringCreateWithCString(0, "madeiraOnboardingRevision", UTF8);
    if (CFPreferencesGetAppIntegerValue(key, kCFPreferencesCurrentApplication, &there) > 0 && there && installed()) {
        text = CFStringCreateWithCString(0, START_LINK, UTF8);
        url = CFURLCreateWithString(0, text, 0);
        application = ((void *(*)(void *, void *))objc_msgSend)(objc_getClass("UIApplication"), sel_registerName("sharedApplication"));
        ((void (*)(void *, void *, CFTypeRef, CFTypeRef, void *))objc_msgSend)(application, sel_registerName("openURL:options:completionHandler:"),
            url, CFDictionaryCreateMutable(0, 0, kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks), 0);
        CFRelease(url);
        CFRelease(text);
    }
    CFRelease(key);
}

__attribute__((constructor)) static void set_up(void)
{
    Dl_info self;
    const char *folder = getenv("HOME");
    char *slash;
    if (!folder || !*folder || !dladdr((const void *)set_up, &self) || !self.file) return;
    snprintf(home, sizeof home, "%s", folder);
    /* .../Madeira.app/Frameworks/Wizard101Setup.dylib */
    snprintf(bundle, sizeof bundle, "%s", self.file);
    for (int i = 0; i < 2; i++) {
        if (!(slash = strrchr(bundle, '/'))) return;
        *slash = 0;
    }
    place(PROGRAM, DRIVE GAME_FOLDER "/" PROGRAM, 1);
    choose_program();
    place("game.cfg", "Library/Application Support/GameConfigs/" CONFIG_NAME, 0);
    place("input.json", "Documents/madeira-input.json", 0);
    add_settings();
    add_to_library();
    CFNotificationCenterAddObserver(CFNotificationCenterGetLocalCenter(), home, opened,
                                    CFStringCreateWithCString(0, "UIApplicationDidBecomeActiveNotification", UTF8), 0, DELIVER_AT_ONCE);
}
