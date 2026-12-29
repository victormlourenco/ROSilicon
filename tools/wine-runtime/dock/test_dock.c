#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

typedef uint16_t WCHAR;
#define MAX_PATH 260
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
#include "rosilicon_dock.h"

static size_t length(const WCHAR *s)
{
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static void check(const WCHAR *image, const char *name, const WCHAR *icon)
{
    struct rosilicon_dock app = {0};
    rosilicon_dock_init(&app, image, length(image));
    if (name) assert(app.name && !strcmp(app.name, name));
    else assert(!app.name);
    assert(!memcmp(app.icon_path, icon, (length(icon) + 1) * sizeof(WCHAR)));
}

int main(void)
{
    check(u"C:\\Gravity\\Ragnarok\\Ragnarok.exe", "Patch Client", u"");
    check(u"C:\\Gravity\\Ragnarok\\SETUP.EXE", "Ragnarok Setup", u"");
    check(u"C:\\Gravity\\Ragnarok\\Ragexe.exe", "Ragnarok",
          u"C:\\Gravity\\Ragnarok\\Ragnarok.exe");
    check(u"Z:\\Alt Profile\\drive_c\\gravity\\Ragnarok\\RAGEXE.EXE", "Ragnarok",
          u"Z:\\Alt Profile\\drive_c\\gravity\\Ragnarok\\Ragnarok.exe");

    check(u"C:/Gravity/Ragnarok/Setup.exe", "Ragnarok Setup", u"");
    check(u"C:\\Other\\Setup.exe", NULL, u"");
    check(u"C:\\NonGravity\\Ragnarok\\Setup.exe", NULL, u"");
    check(u"C:\\Gravity\\Ragnarok\\Ragexe.exe.old", NULL, u"");
    check(u"C:\\Gravity\\Ragnarok\\steam.exe", NULL, u"");
    check(u"C:\\windows\\system32\\winecfg.exe", NULL, u"");
    check(u"Ragexe.exe", NULL, u"");
    check(u"", NULL, u"");

    /* Wine hands the loader a counted NT string. Ignore any following bytes. */
    const WCHAR image[] = u"C:\\Gravity\\Ragnarok\\Setup.exe!";
    struct rosilicon_dock app = {0};
    rosilicon_dock_init(&app, image, ARRAYSIZE(image) - 2);
    assert(app.name && !strcmp(app.name, "Ragnarok Setup"));

    /* Room for Ragexe.exe but no room for the longer sibling name. */
    WCHAR path[MAX_PATH];
    const WCHAR suffix[] = u"\\Gravity\\Ragnarok\\Ragexe.exe";
    for (size_t i = 0; i < MAX_PATH - ARRAYSIZE(suffix); i++) path[i] = 'a';
    memcpy(path + MAX_PATH - ARRAYSIZE(suffix), suffix, sizeof(suffix));
    check(path, "Ragnarok", u"");
    puts("Ragnarok app names and icon selection passed.");
    return 0;
}
