#include <Lyra/Utilities/Sync.h>
#include <Lyra/Utilities/Plugin.h>

namespace lyra
{
    static Mutex& builtin_registry_mutex()
    {
        static Mutex mtx;
        return mtx;
    }

    static HashMap<String, RawBuiltinPluginEntry>& builtin_registry_map()
    {
        static HashMap<String, RawBuiltinPluginEntry> map;
        return map;
    }

    void register_raw_builtin_plugin(CString name, RawBuiltinPluginEntry entry)
    {
        if (!name || !name[0] || !entry.create) return;
        LockGuard<Mutex> lock(builtin_registry_mutex());
        builtin_registry_map()[String(name)] = entry;
    }

    bool find_raw_builtin_plugin(CString name, RawBuiltinPluginEntry& out_entry)
    {
        if (!name || !name[0]) return false;
        LockGuard<Mutex> lock(builtin_registry_mutex());
        auto&            map = builtin_registry_map();
        auto             it  = map.find(String(name));
        if (it == map.end()) return false;
        out_entry = it->second;
        return true;
    }

} // namespace lyra
