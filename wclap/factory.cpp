/*
    The original's factory (plugins/vst/VstPluginFactory.cpp) for both halves: the module has the processors, with the files of
    files.h, the page has the controller with the editor.
*/

#include "files.h"
#include "wclap_limits.h"

#include "SfizzVstController.h"
#include "SfizzVstIDs.h"
#include "SfizzVstState.h"
#include "VstPluginDefs.h"
#include "plugin/InstrumentDescription.h"
#include "base/source/updatehandler.h"
#include <absl/strings/match.h>
#include <ghc/fs_std.hpp>
#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/main/pluginfactory.h"

#include <cstdlib>
#include <cstring>

using namespace instrument_files;

#ifdef __EMSCRIPTEN__
//==============================================================================
#include <emscripten.h>

EM_JS (void, sfizzSay, (const char* text), { Module.sfizzSay (UTF8ToString (text)) });
EM_JS (void, sfizzGot, (), { Module.sfizzGot() });

namespace
{
class PageController;
PageController* page = nullptr;

class PageController final : public SfizzVstController
{
public:
    PageController() { page = this; }
    ~PageController() override { page = nullptr; }

    static FUnknown* createInstance (void*) { return static_cast<Vst::IEditController*> (new PageController); }

    tresult PLUGIN_API notify (Vst::IMessage* message) override
    {
        const auto is = [id = message->getMessageID()] (const char* other) { return std::strcmp (id, other) == 0; };
        if (is ("FilesGot"))
            sfizzGot();
        else if (is ("FilesSay"))
            sfizzSay (getText (*message, "Text").c_str());
        else if (is ("FilesList"))
        {
            std::error_code error;
            fs::remove_all (root, error);
            const auto folder = getText (*message, "Folder"), names = getText (*message, "Names");
            for (size_t start = 0; start < names.size();)
            {
                const auto end = std::min (names.find ('\0', start), names.size());
                if (const auto name = names.substr (start, end - start); isAllowed (name))
                    writeFile (folder + "/" + name, "", 0);
                start = end + 1;
            }
        }
        else if (is ("FilesPicture"))
        {
            const void* data = nullptr;
            uint32 size = 0;
            if (const auto path = getText (*message, "Path"); ! folderOf (path).empty() && message->getAttributes()->getBinary ("Data", data, size) == kResultTrue)
            {
                writeFile (path, data, size);
                sfzDescriptionUpdate_->deferUpdate();
            }
        }
        else
        {
            const auto result = SfizzVstController::notify (message);
            if (is (SfzDescriptionUpdate::getFClassID()))
                askForPictures();
            return result;
        }
        return kResultTrue;
    }

    template <typename Fill>
    void tell (const char* id, Fill&& fill)
    {
        const auto message = Steinberg::owned (allocateMessage());
        if (message == nullptr)
            return;
        message->setMessageID (id);
        fill (*message);
        sendMessage (message);
    }

private:
    void askForPictures()
    {
        const auto description = parseDescriptionBlob (sfzDescriptionUpdate_->getDescription());
        for (const auto& name : { description.image, description.image_controls })
        {
            const auto path = (fs::path (description.rootPath) / name).string();
            std::error_code error;
            if (! name.empty() && ! folderOf (path).empty() && ! fs::exists (path, error))
                tell ("FilesWant", [&] (Vst::IMessage& m) { setText (m, "Path", path); });
        }
    }
};
} // namespace

// For files.js
extern "C"
{
EMSCRIPTEN_KEEPALIVE void sfizz_files_begin (double bytes)
{
    page->tell ("FilesBegin", [=] (Vst::IMessage& m) { m.getAttributes()->setInt ("Bytes", (int64) bytes); });
}
EMSCRIPTEN_KEEPALIVE void sfizz_files_part (const char* path, double size, const void* data, size_t length)
{
    page->tell ("FilesPart", [=] (Vst::IMessage& m)
    {
        setText (m, "Path", path);
        m.getAttributes()->setInt ("Size", (int64) size);
        m.getAttributes()->setBinary ("Data", data, (uint32) length);
    });
}
EMSCRIPTEN_KEEPALIVE void sfizz_files_end (bool isScala, const char* open)
{
    page->tell ("FilesEnd", [=] (Vst::IMessage& m)
    {
        m.getAttributes()->setInt ("Kind", isScala);
        setText (m, "Open", open);
    });
}
}

#else
//==============================================================================
#include "SfizzVstProcessor.h"
#include "base/source/timer.h"

namespace
{
[[maybe_unused]] const bool hasHome = [] // of the module's own file system: the original asks for it
{
    std::error_code error;
    fs::create_directories ("/home/Documents", error);
    return setenv ("HOME", "/home", 1) == 0;
}();

/** What the original leaves to the host or its editor: sending deferred updates. */
class Updates final : public ITimerCallback
{
public:
    static void use (int change)
    {
        static Updates instance;
        instance.users += change;
        if (instance.users > 0 && instance.timer == nullptr)
            instance.timer = Timer::create (&instance, 1000 / 30);
        else if (instance.users <= 0 && instance.timer != nullptr)
            std::exchange (instance.timer, nullptr)->release();
    }

private:
    void onTimer (Timer*) override { UpdateHandler::instance()->triggerDeferedUpdates(); }
    Timer* timer = nullptr;
    int users = 0;
};

template <typename Processor>
class WithFiles final : public Processor, private ITimerCallback
{
public:
    static FUnknown* createInstance (void*) { return static_cast<Vst::IAudioProcessor*> (new WithFiles); }

    tresult PLUGIN_API initialize (FUnknown* context) override
    {
        Updates::use (1);
        const auto result = Processor::initialize (context);
        timer = Timer::create (this, 20);
        return result;
    }
    tresult PLUGIN_API terminate() override
    {
        if (timer != nullptr)
            std::exchange (timer, nullptr)->release();
        Updates::use (-1);
        incoming.cancel();
        const auto result = Processor::terminate();
        uses.set ({});
        return result;
    }

    tresult PLUGIN_API setState (IBStream* stream) override
    {
        wclap_limits::report() = {};
        const auto result = Processor::setState (stream);
        if (result == kResultTrue)
            loaded();
        return result;
    }

    tresult PLUGIN_API notify (Vst::IMessage* message) override
    {
        const auto is = [id = message->getMessageID()] (const char* other) { return std::strcmp (id, other) == 0; };
        const auto number = [&] (const char* id)
        {
            int64 value = 0;
            return message->getAttributes()->getInt (id, value) == kResultTrue && value > 0 ? (uint64_t) value : 0;
        };
        if (is ("FilesBegin"))
            say (incoming.begin (number ("Bytes")));
        else if (is ("FilesPart"))
        {
            const void* data = nullptr;
            uint32 size = 0;
            message->getAttributes()->getBinary ("Data", data, size);
            say (incoming.part (getText (*message, "Path"), number ("Size"), data, size));
            tell ("FilesGot", [] (Vst::IMessage&) {});
        }
        else if (is ("FilesEnd"))
        {
            std::string folder;
            const auto open = getText (*message, "Open");
            say (incoming.end (folder));
            if (! folder.empty() && isAllowed (open))
                load (number ("Kind") != 0 ? "LoadScala" : "LoadSfz", folder + "/" + open);
        }
        else if (is ("FilesWant"))
        {
            if (const auto path = getText (*message, "Path"); ! folderOf (path).empty() && isAllowed (path.substr (sizeof (root))))
                if (const auto data = readFile (path, 32 << 20); ! data.empty())
                    tell ("FilesPicture", [&] (Vst::IMessage& m)
                    {
                        setText (m, "Path", path);
                        m.getAttributes()->setBinary ("Data", data.data(), (uint32) data.size());
                    });
        }
        else
        {
            const auto loads = is ("LoadSfz") || is ("LoadScala");
            if (loads)
                wclap_limits::report() = {};
            const auto result = Processor::notify (message);
            if (loads)
                loaded();
            return result;
        }
        return kResultTrue;
    }

private:
    void load (const char* id, const std::string& path)
    {
        const auto message = Steinberg::owned (this->allocateMessage());
        if (message == nullptr)
            return;
        message->setMessageID (id);
        setText (*message, "File", path);
        notify (message);
    }

    /** Keeps the folders that are used now, and tells the page about them. */
    void loaded()
    {
        MemoryStream stream;
        SfizzVstState state;
        if (this->getState (&stream) != kResultOk || stream.seek (0, IBStream::kIBSeekSet, nullptr) != kResultOk || state.load (&stream) != kResultOk)
            return;
        const auto folder = folderOf (state.sfzFile);
        uses.set ({ folder, folderOf (state.scalaFile) });

        std::string names;
        const auto path = folder.empty() ? std::string (root) : std::string (root) + "/" + folder;
        if (! folder.empty())
            for (const auto& name : list (path))
                if (const auto dot = name.rfind ('.'); dot != name.npos && absl::EqualsIgnoreCase (name.substr (dot), ".sfz"))
                    names += name + '\0';
        tell ("FilesList", [&] (Vst::IMessage& m)
        {
            setText (m, "Folder", path);
            setText (m, "Names", names);
        });

        const auto& report = wclap_limits::report();
        std::error_code error;
        if (! state.sfzFile.empty() && ! fs::exists (state.sfzFile, error))
            say (fs::path (state.sfzFile).filename().string() + " isn't here. Open the folder it is in.");
        else if (report.tooLarge > 0)
            say (std::to_string (report.tooLarge) + " samples were left out: there is no memory for them.");
        else if (! report.missing.empty())
            say (std::to_string (report.missing.size()) + " samples are missing, for instance " + *report.missing.begin() + ". Open the folder that has them all.");
    }

    void say (const std::string& text)
    {
        if (! text.empty())
            tell ("FilesSay", [&] (Vst::IMessage& m) { setText (m, "Text", text); });
    }

    template <typename Fill>
    void tell (const char* id, Fill&& fill)
    {
        const auto message = Steinberg::owned (this->allocateMessage());
        if (message == nullptr)
            return;
        message->setMessageID (id);
        fill (*message);
        this->sendMessage (message);
    }

    void onTimer (Timer*) override { this->workWithoutThread(); }

    Incoming incoming;
    Uses uses;
    Timer* timer = nullptr;
};
} // namespace
#endif

//==============================================================================
BEGIN_FACTORY_DEF (VST3_PLUGIN_VENDOR, VST3_PLUGIN_URL, "mailto:" VST3_PLUGIN_EMAIL)
#ifdef __EMSCRIPTEN__
DEF_CLASS2 (INLINE_UID_FROM_FUID (SfizzVstController_cid), PClassInfo::kManyInstances, kVstComponentControllerClass, VST3_PLUGIN_NAME, 0, "",
            VST3_PLUGIN_VERSION, kVstVersionString, PageController::createInstance)
#else
DEF_CLASS2 (INLINE_UID_FROM_FUID (SfizzVstProcessor_cid), PClassInfo::kManyInstances, kVstAudioEffectClass, VST3_PLUGIN_NAME,
            Vst::kDistributable, Vst::PlugType::kInstrumentSynth, VST3_PLUGIN_VERSION, kVstVersionString, WithFiles<SfizzVstProcessor>::createInstance)
DEF_CLASS2 (INLINE_UID_FROM_FUID (SfizzVstProcessorMulti_cid), PClassInfo::kManyInstances, kVstAudioEffectClass, VST3_PLUGIN_NAME "-multi",
            Vst::kDistributable, Vst::PlugType::kInstrumentSynth, VST3_PLUGIN_VERSION, kVstVersionString, WithFiles<SfizzVstProcessorMulti>::createInstance)
DEF_CLASS2 (INLINE_UID_FROM_FUID (SfizzVstController_cid), PClassInfo::kManyInstances, kVstComponentControllerClass, VST3_PLUGIN_NAME, 0, "",
            VST3_PLUGIN_VERSION, kVstVersionString,
            [] (void*) -> FUnknown* { return static_cast<Vst::IEditController*> (new SfizzVstControllerNoUi); })
#endif
END_FACTORY
