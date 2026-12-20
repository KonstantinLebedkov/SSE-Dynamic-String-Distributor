#include "Pex.h"
#include "Manager.h"
#include "RE/S/SkyrimScriptStore.h"
#include "RE/S/Stream.h"
#include <set>

namespace Pex
{
    namespace
    {
        using Store = RE::SkyrimScript::Store;
        using Error = RE::BSResource::ErrorCode;
        using Mode = RE::BSResource::SeekMode;
        using Index = StringMap<Rules>;
        std::atomic<std::shared_ptr<const Index>> active;
        std::optional<std::string> indexedLanguage;
        using OpenFn = bool(*)(Store*, const char*);
        OpenFn originalOpen{};

        class MemoryStream final : public RE::BSResource::Stream
        {
            std::string bytes;
            mutable std::uint64_t cursor{};
        public:
            explicit MemoryStream(std::string source) :
                Stream(static_cast<std::uint32_t>(source.size())), bytes(std::move(source))
            {
                GetFlags() = 0;
            }
            Error DoOpen() override { cursor = 0; return Error::kNone; }
            void DoClose() override {}
            void DoClone(RE::BSTSmartPointer<Stream>& out) const override
            {
                out.reset(new MemoryStream(bytes));
            }
            Error DoRead(void* dst, std::uint64_t count, std::uint64_t& got) const override
            {
                got = std::min(count, bytes.size() - cursor);
                if (got) std::memcpy(dst, bytes.data() + cursor, got);
                cursor += got;
                return got == count ? Error::kNone : Error::kFileError;
            }
            Error DoWrite(const void*, std::uint64_t, std::uint64_t& written) const override
            {
                written = 0;
                return Error::kUnsupported;
            }
            Error DoSeek(std::uint64_t offset, Mode mode, std::uint64_t& at) const override
            {
                if (mode != Mode::kSet && mode != Mode::kCur && mode != Mode::kEnd)
                    return Error::kInvalidParam;
                auto base = mode == Mode::kSet ? 0 : mode == Mode::kCur ? cursor : bytes.size();
                auto next = base + offset;
                if (next > bytes.size()) return Error::kInvalidParam;
                at = cursor = next;
                return Error::kNone;
            }
        };

        bool open(Store* store, const char* name)
        {
            if (!originalOpen(store, name)) return false;
            if (!name) return true;
            std::string_view key(name);
            key.remove_prefix(key.find_last_of("/\\") + 1);
            if (key.size() > 4 && REX::STR::IEQUALS(key.substr(key.size()-4), ".pex"sv))
                key.remove_suffix(4);
            auto immutable = active.load();
            if (!immutable) return true;
            const auto it = immutable->find(key);
            if (it == immutable->end() || !store->stream || !store->fileIsGood || store->GetPosition()) return true;
            const auto size = store->GetSize();
            if (!size || size > limit) return true;
            bool consumed = false;
            try {
                std::string input(size, '\0');
                consumed = true;
                if (static_cast<int>(store->Read(size, reinterpret_cast<std::byte*>(input.data()))) != 0)
                    throw std::runtime_error("short read");
                auto result = Reader(input, it->second).run();
                if (result.matches) {
                    auto stream = new MemoryStream(std::move(result.bytes));
                    stream->IncRef();
                    auto path = store->relPath;
                    // The engine closes and releases the original resource. The store
                    // owns one reference to the replacement until normal Close().
                    store->Close();
                    store->stream = stream;
                    store->unk20 = 0;
                    store->relPath = path;
                    store->hasOpenFile = store->fileIsGood = true;
                    REX::INFO("PEX {}: applied {} literals", key, result.matches);
                    return true;
                }
                REX::INFO("PEX {}: no matching literals", key);
            } catch (const std::exception& e) {
                REX::WARN("PEX {}: using original ({})", key, e.what());
            }
            if (!consumed) return true;
            store->Close();
            return originalOpen(store, name);
        }
    }

    void install(const std::string& language, const std::vector<std::string>& files)
    {
        if (indexedLanguage == language) return;
        auto next = std::make_shared<Index>();
        std::set<std::tuple<std::string,std::string,std::string,unsigned,unsigned,std::string,std::string>> seen;
        for (const auto& file : files) {
            Rules rows;
            std::string buffer;
            if (auto err = glz::read_file_json(rows, file, buffer); err) {
                REX::WARN("PEX invalid file {}: {}", file, glz::format_error(err, buffer));
                continue;
            }
            for (auto& r : rows) {
                if (r.script.empty() || r.function.empty() || r.original.empty() || r.string.empty() ||
                    r.string.size() > 65535 || r.string.find('\0') != std::string::npos ||
                    !r.count || r.count > 65535 || r.opcode >= 36 || r.operand >= 258) continue;
                if (!seen.emplace(r.script,r.state,r.function,r.opcode,r.operand,r.callee,r.original).second)
                    continue;
                (*next)[r.script].push_back(std::move(r));
            }
        }
        REX::INFO("PEX language '{}' indexed {} classes, {} rules", language, next->size(), seen.size());
        indexedLanguage = language;
        active.store(next);
        if (next->empty() || originalOpen) return;
        REL::Relocation<std::uintptr_t> vtable{ Store::VTABLE[0] };
        originalOpen = reinterpret_cast<OpenFn*>(vtable.address())[6];
        vtable.write_vfunc(6, &open);
    }

}
