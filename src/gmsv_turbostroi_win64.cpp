// GMod x64 Module Entry Point for Clean C++17 Turbostroi
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "GarrysMod/Lua/Interface.h"
#include "turbostroi_shared.h"

using namespace GarrysMod::Lua;

static std::mutex g_cache_mtx;
static std::unordered_map<std::string, std::string> g_file_cache;
static std::vector<std::pair<std::string, std::string>> g_registered_systems;
static std::vector<std::pair<std::string, std::string>> g_pending_load_systems;

static std::mutex g_workers_mtx;
static std::unordered_map<int, std::shared_ptr<ThreadUserData>> g_workers;
static int g_next_worker_id = 1;

static std::shared_ptr<ThreadUserData> GetWorkerFromArg1(ILuaBase* lua) {
    lua->GetField(1, "_sim_userdata");
    int id = lua->IsType(-1, Type::Number) ? static_cast<int>(lua->GetNumber(-1)) : 0;
    lua->Pop();
    if (id <= 0) return nullptr;
    std::lock_guard<std::mutex> lk(g_workers_mtx);
    auto it = g_workers.find(id);
    return (it != g_workers.end()) ? it->second : nullptr;
}

static std::string ReadCachedLuaFile(ILuaBase* lua, const char* filename) {
    {
        std::lock_guard<std::mutex> lk(g_cache_mtx);
        auto it = g_file_cache.find(filename);
        if (it != g_file_cache.end()) return it->second;
    }

    std::string content;
    lua->PushSpecial(SPECIAL_GLOB);
    lua->GetField(-1, "file");
    lua->GetField(-1, "Read");
    lua->PushString(filename);
    lua->PushString("LUA");
    lua->Call(2, 1);
    if (lua->IsType(-1, Type::String)) {
        const char* data = lua->GetString(-1);
        if (data) {
            content = data;
            const std::string old_dll = "gmsv_turbostroi_win32";
            const std::string new_dll = "gmsv_turbostroi_win64";
            size_t pos = 0;
            while ((pos = content.find(old_dll, pos)) != std::string::npos) {
                content.replace(pos, old_dll.size(), new_dll);
                pos += new_dll.size();
            }
            std::lock_guard<std::mutex> lk(g_cache_mtx);
            g_file_cache.emplace(filename, content);
        }
    }
    lua->Pop(3);
    return content;
}

static int API_InitializeTrain(lua_State* state) {
    LUA->PushSpecial(SPECIAL_GLOB);
    LUA->GetField(-1, "CurTime");
    LUA->Call(0, 1);
    double curtime = LUA->GetNumber(-1);
    LUA->Pop(2);

    g_target_time.store(curtime);
    // Do NOT set g_has_external_time=true here: official Metrostroi commented out
    // Turbostroi.SetTargetTime(CurTime()), so workers must advance via steady_clock
    // unless an external caller explicitly invokes SetTargetTime().

    std::vector<std::pair<std::string, std::string>> files;
    files.emplace_back("metrostroi/sv_turbostroi_v2.lua", ReadCachedLuaFile(LUA, "metrostroi/sv_turbostroi_v2.lua"));
    files.emplace_back("metrostroi/sh_failsim.lua", ReadCachedLuaFile(LUA, "metrostroi/sh_failsim.lua"));
    for (const auto& sys : g_registered_systems) {
        files.emplace_back(sys.second, ReadCachedLuaFile(LUA, sys.second.c_str()));
    }

    auto pending = g_pending_load_systems;
    g_pending_load_systems.clear();

    auto ud = CreateTrainWorker(curtime, files, pending);
    int wid = 0;
    {
        std::lock_guard<std::mutex> lk(g_workers_mtx);
        wid = g_next_worker_id++;
        g_workers[wid] = ud;
    }
    LUA->PushNumber(wid);
    LUA->SetField(1, "_sim_userdata");

    LUA->PushSpecial(SPECIAL_GLOB);
    LUA->GetField(-1, "Msg");
    char msg[128];
    std::snprintf(msg, sizeof(msg), "Turbostroi x64: Initialized train worker #%d (%zu systems)\n", wid, pending.size());
    LUA->PushString(msg);
    LUA->Call(1, 0);
    LUA->Pop();
    return 0;
}

static int API_DeinitializeTrain(lua_State* state) {
    LUA->GetField(1, "_sim_userdata");
    int wid = LUA->IsType(-1, Type::Number) ? static_cast<int>(LUA->GetNumber(-1)) : 0;
    LUA->Pop();

    std::shared_ptr<ThreadUserData> ud;
    if (wid > 0) {
        std::lock_guard<std::mutex> lk(g_workers_mtx);
        auto it = g_workers.find(wid);
        if (it != g_workers.end()) {
            ud = it->second;
            g_workers.erase(it);
        }
    }
    if (ud) {
        StopTrainWorker(ud);
    }

    LUA->PushNil();
    LUA->SetField(1, "_sim_userdata");
    return 0;
}

static int API_LoadSystem(lua_State* state) {
    const char* name = LUA->GetString(1);
    const char* type = LUA->GetString(2);
    if (name && type) {
        g_pending_load_systems.emplace_back(name, type);
    }
    return 0;
}

static int API_RegisterSystem(lua_State* state) {
    const char* name = LUA->GetString(1);
    const char* path = LUA->GetString(2);
    if (name && path) {
        g_registered_systems.emplace_back(name, path);
    }
    return 0;
}

static int API_SendMessage(lua_State* state) {
    LUA->CheckType(2, Type::Number);
    LUA->CheckType(3, Type::String);
    LUA->CheckType(4, Type::String);
    LUA->CheckType(5, Type::Number);
    LUA->CheckType(6, Type::Number);

    auto ud = GetWorkerFromArg1(LUA);

    bool ok = false;
    if (ud && !ud->finished.load()) {
        thread_msg tmsg{};
        tmsg.message = static_cast<int>(LUA->GetNumber(2));
        std::strncpy(tmsg.system_name, LUA->GetString(3), 63);
        tmsg.system_name[63] = '\0';
        std::strncpy(tmsg.name, LUA->GetString(4), 63);
        tmsg.name[63] = '\0';
        tmsg.index = LUA->GetNumber(5);
        tmsg.value = LUA->GetNumber(6);

        std::lock_guard<std::mutex> lk(ud->mtx_to_thread);
        if (ud->sim_to_thread.size() < 4096) {
            ud->sim_to_thread.push_back(tmsg);
            ok = true;
        }
    }
    LUA->PushBool(ok);
    return 1;
}

static int API_RecvMessages(lua_State* state) {
    auto ud = GetWorkerFromArg1(LUA);
    if (!ud) return 0;

    std::deque<thread_msg> batch;
    {
        std::lock_guard<std::mutex> lk(ud->mtx_to_sim);
        batch.swap(ud->thread_to_sim);
    }

    LUA->CreateTable();
    int i = 0;
    for (const auto& tmsg : batch) {
        LUA->PushNumber(i++);
        LUA->CreateTable();
        LUA->PushNumber(1); LUA->PushNumber(tmsg.message);     LUA->RawSet(-3);
        LUA->PushNumber(2); LUA->PushString(tmsg.system_name); LUA->RawSet(-3);
        LUA->PushNumber(3); LUA->PushString(tmsg.name);        LUA->RawSet(-3);
        LUA->PushNumber(4); LUA->PushNumber(tmsg.index);       LUA->RawSet(-3);
        LUA->PushNumber(5); LUA->PushNumber(tmsg.value);       LUA->RawSet(-3);
        LUA->RawSet(-3);
    }
    return 1;
}

static int API_RecvMessage(lua_State* state) {
    auto ud = GetWorkerFromArg1(LUA);
    if (!ud) return 0;

    thread_msg tmsg{};
    bool has = false;
    {
        std::lock_guard<std::mutex> lk(ud->mtx_to_sim);
        if (!ud->thread_to_sim.empty()) {
            tmsg = ud->thread_to_sim.front();
            ud->thread_to_sim.pop_front();
            has = true;
        }
    }
    if (has) {
        LUA->PushNumber(tmsg.message);
        LUA->PushString(tmsg.system_name);
        LUA->PushString(tmsg.name);
        LUA->PushNumber(tmsg.index);
        LUA->PushNumber(tmsg.value);
        return 5;
    }
    return 0;
}

static void FlushPrintQueue(ILuaBase* lua) {
    std::deque<std::string> msgs;
    {
        std::lock_guard<std::mutex> lk(g_print_mtx);
        if (g_print_queue.empty()) return;
        msgs.swap(g_print_queue);
    }
    lua->PushSpecial(SPECIAL_GLOB);
    lua->GetField(-1, "Msg");
    for (const auto& msg : msgs) {
        lua->Push(-1);
        lua->PushString(msg.c_str());
        lua->Call(1, 0);
    }
    lua->Pop(2);
}

static int API_ReadAvailable(lua_State* state) {
    FlushPrintQueue(LUA);
    auto ud = GetWorkerFromArg1(LUA);
    int cnt = 0;
    if (ud) {
        std::lock_guard<std::mutex> lk(ud->mtx_to_sim);
        cnt = static_cast<int>(ud->thread_to_sim.size());
    }
    LUA->PushNumber(cnt);
    return 1;
}

static int API_SetTargetTime(lua_State* state) {
    if (LUA->IsType(1, Type::Number)) {
        g_target_time.store(LUA->GetNumber(1));
        g_has_external_time.store(true);
    }
    FlushPrintQueue(LUA);
    return 0;
}

static int API_SetSimulationFPS(lua_State* state) {
    if (LUA->IsType(1, Type::Number)) {
        g_rate.store(LUA->GetNumber(1));
    }
    return 0;
}

static int API_SetMTAffinityMask(lua_State* state) {
    if (LUA->IsType(1, Type::Number)) {
        int mask = static_cast<int>(LUA->GetNumber(1));
        if (mask != 0) {
            SetThreadAffinityMask(GetCurrentThread(), static_cast<DWORD_PTR>(mask));
        }
    }
    return 0;
}

static int API_SetSTAffinityMask(lua_State* state) {
    if (LUA->IsType(1, Type::Number)) {
        g_sim_affinity.store(static_cast<int>(LUA->GetNumber(1)));
    }
    return 0;
}

static int API_NoOp(lua_State* state) {
    return 0;
}

static void StopAllWorkers() {
    std::vector<std::shared_ptr<ThreadUserData>> to_stop;
    {
        std::lock_guard<std::mutex> lk(g_workers_mtx);
        to_stop.reserve(g_workers.size());
        for (auto& kv : g_workers) {
            to_stop.push_back(kv.second);
        }
        g_workers.clear();
    }
    for (auto& ud : to_stop) {
        StopTrainWorker(ud);
    }
    g_registered_systems.clear();
    g_pending_load_systems.clear();
    {
        std::lock_guard<std::mutex> lk(g_cache_mtx);
        g_file_cache.clear();
    }
    {
        std::lock_guard<std::mutex> lk(g_print_mtx);
        g_print_queue.clear();
    }
    g_has_external_time.store(false);
}

GMOD_MODULE_OPEN() {
    LUA->PushSpecial(SPECIAL_GLOB);
    LUA->GetField(-1, "SERVER");
    if (LUA->IsType(-1, Type::Nil)) {
        LUA->Pop(2);
        return 0;
    }
    LUA->Pop();

    LUA->CreateTable();
    LUA->PushCFunction(API_InitializeTrain);   LUA->SetField(-2, "InitializeTrain");
    LUA->PushCFunction(API_DeinitializeTrain); LUA->SetField(-2, "DeinitializeTrain");
    LUA->PushCFunction(API_NoOp);              LUA->SetField(-2, "StartRailNetwork");
    LUA->PushCFunction(API_SendMessage);       LUA->SetField(-2, "SendMessage");
    LUA->PushCFunction(API_NoOp);              LUA->SetField(-2, "RnSendMessage");
    LUA->PushCFunction(API_RecvMessages);      LUA->SetField(-2, "RecvMessages");
    LUA->PushCFunction(API_RecvMessage);       LUA->SetField(-2, "RecvMessage");
    LUA->PushCFunction(API_NoOp);              LUA->SetField(-2, "RnRecvMessages");
    LUA->PushCFunction(API_LoadSystem);        LUA->SetField(-2, "LoadSystem");
    LUA->PushCFunction(API_RegisterSystem);    LUA->SetField(-2, "RegisterSystem");
    LUA->PushCFunction(API_ReadAvailable);     LUA->SetField(-2, "ReadAvailable");
    LUA->PushCFunction(API_SetSimulationFPS);  LUA->SetField(-2, "SetSimulationFPS");
    LUA->PushCFunction(API_SetMTAffinityMask); LUA->SetField(-2, "SetMTAffinityMask");
    LUA->PushCFunction(API_SetSTAffinityMask); LUA->SetField(-2, "SetSTAffinityMask");
    LUA->PushCFunction(API_SetTargetTime);     LUA->SetField(-2, "SetTargetTime");
    LUA->SetField(-2, "Turbostroi");

    LUA->GetField(-1, "Msg");
    char banner[256];
    std::snprintf(banner, sizeof(banner),
        "Metrostroi: Clean C++17 Turbostroi x64 v1.1.1 initialized (%u CPU threads)!\n",
        std::thread::hardware_concurrency());
    LUA->PushString(banner);
    LUA->Call(1, 0);
    LUA->Pop();
    return 0;
}

GMOD_MODULE_CLOSE() {
    StopAllWorkers();
    return 0;
}
