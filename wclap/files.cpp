#include "files.h"

#include "SfizzVstState.h"
#include "public.sdk/source/common/memorystream.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <new>
#include <string_view>
#include <utility>

namespace fs = std::filesystem;
using namespace Steinberg;

namespace instrument_files
{
std::string folderOf (const std::string& path)
{
    constexpr size_t start = sizeof (root); // with the slash behind it
    if (path.size() < start + 18 || path.compare (0, start, "/sfz/") != 0 || path[start + 16] != '/')
        return {};
    const auto name = path.substr (start, 16);
    return name.find_first_not_of ("0123456789abcdef") == name.npos ? name : std::string();
}

bool isAllowed (const std::string& path)
{
    if (path.empty() || path.size() > 2048 || path.front() == '/' || path.find ('\0') != path.npos)
        return false;
    for (std::string_view rest (path); ! rest.empty();)
    {
        const auto end = std::min (rest.find ('/'), rest.size());
        const auto part = rest.substr (0, end);
        if (part.empty() || part == "." || part == "..")
            return false;
        rest.remove_prefix (std::min (end + 1, rest.size()));
    }
    return path.back() != '/';
}

std::string getText (Vst::IMessage& message, const char* id)
{
    const void* data = nullptr;
    uint32 size = 0;
    return message.getAttributes()->getBinary (id, data, size) == kResultTrue ? std::string (static_cast<const char*> (data), size) : std::string();
}

void setText (Vst::IMessage& message, const char* id, const std::string& text)
{
    message.getAttributes()->setBinary (id, text.data(), (uint32) text.size());
}

bool writeFile (const std::string& path, const void* data, size_t size)
{
    std::error_code error;
    fs::create_directories (fs::path (path).parent_path(), error);
    auto* file = std::fopen (path.c_str(), "wb");
    if (file == nullptr)
        return false;
    const auto done = std::fwrite (data, 1, size, file) == size;
    return std::fclose (file) == 0 && done;
}

std::vector<char> readFile (const std::string& path, size_t most)
{
    std::error_code error;
    const auto size = fs::is_regular_file (path, error) ? fs::file_size (path, error) : 0;
    std::vector<char> data;
    if (size == 0 || size > most)
        return data;
    if (auto* file = std::fopen (path.c_str(), "rb"))
    {
        data.resize ((size_t) size);
        data.resize (std::fread (data.data(), 1, data.size(), file));
        std::fclose (file);
    }
    return data;
}

std::vector<std::string> list (const std::string& folder)
{
    std::vector<std::string> names;
    std::error_code error;
    for (fs::recursive_directory_iterator it (folder, error), end; ! error && it != end; it.increment (error))
        if (std::error_code e; it->is_regular_file (e))
            names.push_back (it->path().string().substr (folder.size() + 1));
    std::sort (names.begin(), names.end());
    return names;
}

#ifndef __EMSCRIPTEN__
namespace
{
struct Folder
{
    uint64_t bytes = 0;
    int users = 0;
};
std::map<std::string, Folder>& folders()
{
    static auto* all = new std::map<std::string, Folder>; // instances end after the module's static objects
    return *all;
}
uint64_t bytesHeld()
{
    uint64_t bytes = 0;
    for (const auto& [name, folder] : folders())
        bytes += folder.bytes;
    return bytes;
}

std::string pathOf (const std::string& name) { return std::string (root) + "/" + name; }

void add (uint64_t& checksum, const void* data, size_t size) // FNV-1a
{
    for (const auto* p = static_cast<const uint8_t*> (data); size > 0; --size)
        checksum = (checksum ^ *p++) * 0x100000001b3ull;
}

/** An empty file of its final size: written in pieces, it would be copied again and again. */
std::FILE* create (const std::string& path, uint64_t size)
{
    std::error_code error;
    fs::create_directories (fs::path (path).parent_path(), error);
    if (auto* file = std::fopen (path.c_str(), "wb"))
    {
        std::fclose (file);
        fs::resize_file (path, size, error);
        if (! error)
            return std::fopen (path.c_str(), "r+b");
    }
    return nullptr;
}

constexpr char noMemory[] = "There is no memory left for this instrument.";
constexpr char damaged[] = "The files didn't arrive as they should. Please open them again.";
} // namespace

std::string Incoming::begin (uint64_t bytes)
{
    cancel();
    if (bytes > maxInstrumentBytes)
        return "This is too large: an instrument can have 256 MB of files here.";
    if (bytesHeld() + bytes > maxAllBytes)
        return "All instances of sfizz together can hold 512 MB of files. Close one of them first.";
    static int count = 0;
    staging = std::string (root) + "/new" + std::to_string (++count);
    announced = bytes;
    received = 0;
    checksum = 0xcbf29ce484222325ull;
    return {};
}

std::string Incoming::part (const std::string& path, uint64_t size, const void* data, size_t length)
{
    if (staging.empty())
        return {}; // of an instrument that was refused
    if (file == nullptr)
    {
        if (! isAllowed (path) || size > announced - received)
            return cancel(), damaged;
        try
        {
            file = create (staging + "/" + path, size);
        }
        catch (const std::bad_alloc&) {}
        if (file == nullptr)
            return cancel(), noMemory;
        currentPath = path;
        currentLeft = size;
        add (checksum, path.data(), path.size() + 1);
        add (checksum, &size, sizeof (size));
    }
    if (path != currentPath || length > currentLeft || std::fwrite (data, 1, length, file) != length)
        return cancel(), damaged;
    add (checksum, data, length);
    received += length;
    currentLeft -= length;
    if (currentLeft == 0)
        std::fclose (std::exchange (file, nullptr));
    return {};
}

std::string Incoming::end (std::string& folder)
{
    if (staging.empty())
        return {};
    if (file != nullptr || received != announced)
        return cancel(), damaged;
    char name[17];
    std::snprintf (name, sizeof (name), "%016llx", (unsigned long long) checksum);
    std::error_code error;
    if (folders().count (name) == 0)
    {
        fs::rename (staging, pathOf (name), error);
        if (error)
            return cancel(), damaged;
        folders()[name].bytes = received;
        staging.clear();
    }
    cancel(); // it is there already
    folder = pathOf (name);
    return {};
}

void Incoming::cancel()
{
    if (file != nullptr)
        std::fclose (std::exchange (file, nullptr));
    std::error_code error;
    if (! staging.empty())
        fs::remove_all (staging, error);
    staging.clear();
}

void Uses::set (std::set<std::string> wanted)
{
    wanted.erase ("");
    for (const auto& name : wanted)
        if (const auto found = folders().find (name); found != folders().end())
            ++found->second.users;
    for (const auto& name : held)
        if (const auto found = folders().find (name); found != folders().end())
            --found->second.users;
    held = std::move (wanted);
    for (auto it = folders().begin(); it != folders().end();)
    {
        std::error_code error;
        if (it->second.users <= 0)
        {
            fs::remove_all (pathOf (it->first), error);
            it = folders().erase (it);
        }
        else
            ++it;
    }
}
#endif
} // namespace instrument_files

#ifndef __EMSCRIPTEN__
//==============================================================================
// The session's files, behind its state: "sfizz files 0001", u32 count, for each u32 length and the path below /sfz, u64 size, contents
namespace wclap_vst3
{
using WriteBytes = std::function<bool (const void*, size_t)>;
using ReadBytes = std::function<bool (void*, size_t)>;
using namespace instrument_files;

static constexpr char magic[] = "sfizz files 0001"; // 16 characters

bool saveSessionFiles (Vst::IComponent& component, const WriteBytes& write)
{
    MemoryStream stream;
    SfizzVstState state;
    if (component.getState (&stream) != kResultOk || stream.seek (0, IBStream::kIBSeekSet, nullptr) != kResultOk || state.load (&stream) != kResultOk)
        return false;

    std::vector<std::string> paths;
    for (const auto& name : std::set<std::string> { folderOf (state.sfzFile), folderOf (state.scalaFile) })
        if (folders().count (name) != 0)
            for (const auto& path : list (pathOf (name)))
                paths.push_back (name + "/" + path);
    if (paths.empty())
        return true;

    const auto count = (uint32_t) paths.size();
    if (! write (magic, 16) || ! write (&count, 4))
        return false;
    std::vector<char> block (1 << 20);
    for (const auto& path : paths)
    {
        const auto length = (uint32_t) path.size();
        std::error_code error;
        uint64_t left = fs::file_size (pathOf (path), error);
        auto* file = std::fopen (pathOf (path).c_str(), "rb");
        auto ok = ! error && file != nullptr && write (&length, 4) && write (path.data(), length) && write (&left, 8);
        while (ok && left > 0)
        {
            const auto size = (size_t) std::min<uint64_t> (left, block.size());
            ok = std::fread (block.data(), 1, size, file) == size && write (block.data(), size);
            left -= size;
        }
        if (file != nullptr)
            std::fclose (file);
        if (! ok)
            return false;
    }
    return true;
}

/** False for a damaged session. Files there is no room for are left out: the state is loaded, its instrument is missing. */
bool loadSessionFiles (Vst::IComponent&, const ReadBytes& read)
{
    char found[16];
    uint32_t count = 0;
    if (! read (found, 16)) // none
        return true;
    if (std::memcmp (found, magic, 16) != 0 || ! read (&count, 4))
        return false;

    std::set<std::string> known; // the files of one that is there are the same
    std::set<std::string> added;
    for (const auto& [name, folder] : folders())
        known.insert (name);
    const auto fail = [&added]
    {
        for (const auto& name : added)
        {
            std::error_code error;
            fs::remove_all (pathOf (name), error);
            folders().erase (name);
        }
        return false;
    };
    std::vector<char> block (1 << 20);
    for (; count > 0; --count)
    {
        uint32_t length = 0;
        uint64_t left = 0;
        if (! read (&length, 4) || length < 18 || length > 4096)
            return fail();
        std::string path (length, 0);
        if (! read (path.data(), length) || ! read (&left, 8) || ! isAllowed (path))
            return fail();
        const auto name = folderOf (pathOf (path));
        if (name.empty())
            return fail();

        std::FILE* file = nullptr;
        if (known.count (name) == 0 && left <= maxAllBytes && bytesHeld() + left <= maxAllBytes)
        {
            try
            {
                file = create (pathOf (path), left);
            }
            catch (const std::bad_alloc&) {}
            if (file != nullptr)
            {
                added.insert (name);
                folders()[name].bytes += left;
            }
        }
        while (left > 0)
        {
            const auto size = (size_t) std::min<uint64_t> (left, block.size());
            const auto ok = read (block.data(), size) && (file == nullptr || std::fwrite (block.data(), 1, size, file) == size);
            if (! ok)
            {
                if (file != nullptr)
                    std::fclose (file);
                return fail();
            }
            left -= size;
        }
        if (file != nullptr)
            std::fclose (file);
    }
    return true;
}
} // namespace wclap_vst3
#endif
