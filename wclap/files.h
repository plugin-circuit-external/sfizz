/*
    Instruments are files, and a page can't read the computer's folders. The user opens or drops a folder, files or a ZIP in the page
    (files.js), which sends them to the module in pieces. There they lie at /sfz/<checksum>/<path>, so a path means the same sound in
    every session. A session carries the folders it uses. The page has the names of the SFZ files only, as empty files at the same
    place: the original's editor looks them up there.

    The messages, both ways as IMessage:
        FilesBegin  page: "Bytes" of all files
        FilesPart   page: "Path", "Size" of that file, "Data" (the next piece of it). The module answers with FilesGot
        FilesEnd    page: "Kind" (Scala or not), "Open", the path to load
        FilesList   module: "Folder" and its "Names", each with a 0 behind it
        FilesSay    module: "Text" for the user
        FilesWant   page: "Path" of a picture. The module answers with FilesPicture: "Path", "Data"
*/
#pragma once

#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivstmessage.h"

#include <cstdint>
#include <cstdio>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace instrument_files
{
constexpr uint64_t maxInstrumentBytes = 256u << 20; // files.js has it too
constexpr uint64_t maxAllBytes = 512u << 20;        // of all instances in this module

constexpr char root[] = "/sfz";

/** The folder's name in "/sfz/<checksum>/...", or nothing. */
std::string folderOf (const std::string& path);
/** Whether a path from outside stays in its folder. */
bool isAllowed (const std::string& path);

std::string getText (Steinberg::Vst::IMessage& message, const char* id);
void setText (Steinberg::Vst::IMessage& message, const char* id, const std::string& text);

bool writeFile (const std::string& path, const void* data, size_t size);
std::vector<char> readFile (const std::string& path, size_t most);
/** Relative paths of all files below a folder, sorted. */
std::vector<std::string> list (const std::string& folder);

#ifndef __EMSCRIPTEN__
/** Receives one instrument from the page. */
class Incoming
{
public:
    ~Incoming() { cancel(); }

    /** These return what to tell the user if it goes wrong. */
    std::string begin (uint64_t bytes);
    std::string part (const std::string& path, uint64_t size, const void* data, size_t length);
    /** folder is where the files are now. */
    std::string end (std::string& folder);
    void cancel();

private:
    std::string staging, currentPath;
    std::FILE* file = nullptr;
    uint64_t announced = 0, received = 0, currentLeft = 0, checksum = 0;
};

/** The folders an instance uses. One that nobody uses any more is deleted. Main thread, as everything here. */
class Uses
{
public:
    ~Uses() { set ({}); }
    void set (std::set<std::string> wanted);

private:
    std::set<std::string> held;
};
#endif
} // namespace instrument_files
