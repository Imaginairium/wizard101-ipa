/* Stands in for WizardGraphicalClient.exe: notes how it was started and whether the launcher's window is
 * still there, then exits, with an error if there is a file "fail". With "look" it only answers whether
 * the launcher's window shows "Try again". */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int count, char **words)
{
    HWND window = FindWindowA("PlayWizard101", NULL);
    if (count > 1 && !strcmp(words[1], "look")) return window && FindWindowExA(window, NULL, "BUTTON", "Try again") ? 0 : 1;
    char folder[MAX_PATH];
    FILE *f = fopen("started.txt", "w");
    GetCurrentDirectoryA(sizeof folder, folder);
    fprintf(f, "%s\n%s\n", folder, GetCommandLineA());
    if (getenv("SteamAppId")) fprintf(f, "SteamAppId %s\n", getenv("SteamAppId"));
    if (window) fprintf(f, "covered\n");
    fclose(f);
    return GetFileAttributesA("fail") != INVALID_FILE_ATTRIBUTES ? 3 : 0;
}
