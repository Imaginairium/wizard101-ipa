/* The few CoreFoundation calls ios/setup.c makes, keeping the app's preferences in $HOME/prefs.txt as "key=value;..." */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct { int kind, count; char text[256]; const void *keys[8], *values[8]; } Object; /* 1 string, 2 dictionary */
typedef const Object *Ref;
const void *kCFPreferencesCurrentApplication = 0;
const char kCFTypeDictionaryKeyCallBacks[1], kCFTypeDictionaryValueCallBacks[1];
static const char *file(void) { static char p[1024]; snprintf(p, sizeof p, "%s/prefs.txt", getenv("HOME")); return p; }
Ref CFStringCreateWithCString(Ref a, const char *s, unsigned e) { Object *o = calloc(1, sizeof *o); (void)a; (void)e; o->kind = 1; strcpy(o->text, s); return o; }
void CFRelease(Ref o) { if (!o) abort(); }
unsigned long CFGetTypeID(Ref o) { return o->kind; }
unsigned long CFDictionaryGetTypeID(void) { return 2; }
Object *CFDictionaryCreateMutable(Ref a, long n, const void *k, const void *v) { Object *o = calloc(1, sizeof *o); (void)a; (void)n; (void)k; (void)v; o->kind = 2; return o; }
Object *CFDictionaryCreateMutableCopy(Ref a, long n, Ref d) { Object *o = malloc(sizeof *o); (void)a; (void)n; *o = *d; return o; }
unsigned char CFDictionaryContainsKey(Ref d, Ref k) { for (int i = 0; i < d->count; i++) if (!strcmp(((Ref)d->keys[i])->text, k->text)) return 1; return 0; }
void CFDictionarySetValue(Object *d, Ref k, Ref v) { d->keys[d->count] = k; d->values[d->count++] = v; }
Ref CFPreferencesCopyAppValue(Ref key, Ref app)
{
    char k[64], v[64];
    FILE *f = fopen(file(), "r");
    Object *d;
    (void)app;
    if (!f || strcmp(key->text, "MadeiraDockStartProgram")) return 0;
    d = CFDictionaryCreateMutable(0, 0, 0, 0);
    while (fscanf(f, "%63[^=]=%63[^;];", k, v) == 2) CFDictionarySetValue(d, CFStringCreateWithCString(0, k, 0), CFStringCreateWithCString(0, v, 0));
    fclose(f);
    return d;
}
void CFPreferencesSetAppValue(Ref key, Ref d, Ref app)
{
    FILE *f = fopen(file(), "w");
    (void)key; (void)app;
    for (int i = 0; i < d->count; i++) fprintf(f, "%s=%s;", ((Ref)d->keys[i])->text, ((Ref)d->values[i])->text);
    fclose(f);
}
unsigned char CFPreferencesAppSynchronize(Ref app) { (void)app; return 1; }
/* Opening the app's own link, noted in $HOME/opened.txt. The app becomes active twice as the program ends. */
static void (*active)(Ref, void *, Ref, const void *, Ref);
Ref CFNotificationCenterGetLocalCenter(void) { return 0; }
void CFNotificationCenterAddObserver(Ref c, const void *o, void (*f)(Ref, void *, Ref, const void *, Ref), Ref name, const void *of, long how)
{ (void)c; (void)o; (void)of; (void)how; if (!strcmp(name->text, "UIApplicationDidBecomeActiveNotification")) active = f; }
__attribute__((destructor)) static void become_active(void) { if (active) { active(0, 0, 0, 0, 0); active(0, 0, 0, 0, 0); } }
long CFPreferencesGetAppIntegerValue(Ref key, Ref app, unsigned char *there)
{ const char *seen = getenv("SEEN"); (void)app; *there = seen && !strcmp(key->text, "madeiraOnboardingRevision"); return *there ? atoi(seen) : 0; }
static const char *link_text;
Ref CFURLCreateWithString(Ref a, Ref s, Ref base) { static Object url; (void)a; (void)base; link_text = strdup(s->text); return &url; }
void *objc_getClass(const char *n) { return strcmp(n, "UIApplication") ? 0 : (void *)n; }
void *sel_registerName(const char *n) { return (void *)n; }
void *objc_msgSend(void *to, const char *what, ...)
{
    char p[1024];
    FILE *f;
    if (!to) abort();
    if (!strcmp(what, "sharedApplication")) return to;
    if (strcmp(what, "openURL:options:completionHandler:")) abort();
    snprintf(p, sizeof p, "%s/opened.txt", getenv("HOME"));
    f = fopen(p, "a");
    fprintf(f, "%s\n", link_text);
    fclose(f);
    return 0;
}
