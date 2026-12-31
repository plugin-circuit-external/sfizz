// The editor's NativeHelpers.cpp and VSTGUIHelpers.cpp for a page.

#include "editor/NativeHelpers.h"
#include "editor/VSTGUIHelpers.h"

#include <emscripten.h>

EM_JS (void, sfizzChoose, (const char* what), { Module.sfizzChoose (UTF8ToString (what)) });

void chooseFilesInPage (const char* what) { sfizzChoose (what); }

bool openURLWithExternalProgram (const char* url)
{
    EM_ASM ({ window.open (UTF8ToString ($0), "_blank", "noopener") }, url);
    return true;
}
bool openFileInExternalEditor (const char*) { return false; }
bool openDirectoryInExplorer (const char*) { return false; }
bool askQuestion (const char*) { return false; }
bool isZenityAvailable() { return true; }
std::string getOperatingSystemName() { return "WebAssembly"; }
std::string getProcessorName() { return "wasm32"; }
std::string getCurrentProcessName() { return "browser"; }

fs::path getResourceBasePath() { return "/resources"; }
