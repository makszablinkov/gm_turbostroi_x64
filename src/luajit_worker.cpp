// LuaJIT x64 worker thread for clean C++17 Turbostroi
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "lua.hpp"
#include "turbostroi_shared.h"

static double GetClockSeconds() {
    static const auto start = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(now - start).count();
}

std::atomic<double> g_target_time{0.0};
std::atomic<bool>   g_has_external_time{false};
std::atomic<double> g_rate{33.0};
std::atomic<int>    g_sim_affinity{0};

std::mutex g_print_mtx;
std::deque<std::string> g_print_queue;

void PushPrint(const std::string& s) {
    std::lock_guard<std::mutex> lk(g_print_mtx);
    if (g_print_queue.size() < 128) {
        g_print_queue.push_back(s);
    }
}

static int shared_print(lua_State* L) {
    int n = lua_gettop(L);
    std::string out;
    lua_getglobal(L, "tostring");
    for (int i = 1; i <= n; ++i) {
        lua_pushvalue(L, -1);
        lua_pushvalue(L, i);
        lua_call(L, 1, 1);
        const char* s = lua_tostring(L, -1);
        if (s) {
            if (!out.empty()) out += '\t';
            out += s;
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    out += '\n';
    PushPrint(out);
    return 0;
}

extern "C" __declspec(dllexport) bool ThreadSendMessage(
    void* p, int message, const char* system_name, const char* name, double index, double value
) {
    auto* ud = static_cast<ThreadUserData*>(p);
    if (!ud || ud->finished.load()) return false;

    thread_msg msg{};
    msg.message = message;
    if (system_name) {
        std::strncpy(msg.system_name, system_name, 63);
        msg.system_name[63] = '\0';
    }
    if (name) {
        std::strncpy(msg.name, name, 63);
        msg.name[63] = '\0';
    }
    msg.index = index;
    msg.value = value;

    std::lock_guard<std::mutex> lk(ud->mtx_to_sim);
    if (ud->thread_to_sim.size() >= 4096) return false;
    ud->thread_to_sim.push_back(msg);
    return true;
}

extern "C" __declspec(dllexport) thread_msg ThreadRecvMessage(void* p) {
    thread_msg msg{};
    auto* ud = static_cast<ThreadUserData*>(p);
    if (!ud) return msg;

    std::lock_guard<std::mutex> lk(ud->mtx_to_thread);
    if (!ud->sim_to_thread.empty()) {
        msg = ud->sim_to_thread.front();
        ud->sim_to_thread.pop_front();
    }
    return msg;
}

extern "C" __declspec(dllexport) int ThreadReadAvailable(void* p) {
    auto* ud = static_cast<ThreadUserData*>(p);
    if (!ud) return 0;
    std::lock_guard<std::mutex> lk(ud->mtx_to_thread);
    return static_cast<int>(ud->sim_to_thread.size());
}

static int thread_recvmessages(lua_State* L) {
    lua_getglobal(L, "_userdata");
    auto* ud = static_cast<ThreadUserData*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    if (!ud) return 0;

    std::deque<thread_msg> batch;
    {
        std::lock_guard<std::mutex> lk(ud->mtx_to_thread);
        batch.swap(ud->sim_to_thread);
    }

    lua_createtable(L, static_cast<int>(batch.size()), 0);
    int idx = 0;
    for (const auto& tmsg : batch) {
        lua_createtable(L, 5, 0);
        lua_pushnumber(L, tmsg.message);     lua_rawseti(L, -2, 1);
        lua_pushstring(L, tmsg.system_name); lua_rawseti(L, -2, 2);
        lua_pushstring(L, tmsg.name);        lua_rawseti(L, -2, 3);
        lua_pushnumber(L, tmsg.index);       lua_rawseti(L, -2, 4);
        lua_pushnumber(L, tmsg.value);       lua_rawseti(L, -2, 5);
        lua_rawseti(L, -2, idx++);
    }
    return 1;
}

static void ThreadSimulation(std::shared_ptr<ThreadUserData> ud) {
    lua_State* L = static_cast<lua_State*>(ud->L);
    int last_affinity = 0;

    while (ud && !ud->finished.load()) {
        int aff = g_sim_affinity.load(std::memory_order_relaxed);
        if (aff != 0 && aff != last_affinity) {
            SetThreadAffinityMask(GetCurrentThread(), static_cast<DWORD_PTR>(aff));
            last_affinity = aff;
        }

        lua_settop(L, 0);

        bool has_ext = g_has_external_time.load(std::memory_order_relaxed);
        double tgt = has_ext ? g_target_time.load(std::memory_order_relaxed) : GetClockSeconds();
        bool idle = !(ud->current_time < tgt);
        if (!idle) {
            ud->current_time = tgt;
        }

        lua_pushnumber(L, ud->current_time);
        lua_setglobal(L, "CurrentTime");

        lua_getglobal(L, "Think");
        if (lua_isfunction(L, -1)) {
            lua_pushboolean(L, idle ? 1 : 0);
            if (lua_pcall(L, 1, 0, 0) != 0) {
                const char* err = lua_tostring(L, -1);
                if (err) PushPrint(std::string("[Turbostroi] ") + err + "\n");
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }

        double r = g_rate.load();
        if (r < 10.0) r = 10.0;
        if (r > 100.0) r = 100.0;
        auto wait_ms = std::chrono::milliseconds(static_cast<int>(1000.0 / r));
        std::unique_lock<std::mutex> lk(ud->mtx_wake);
        ud->cv_wake.wait_for(lk, wait_ms, [&]() { return ud->finished.load(); });
    }

    if (L) {
        lua_close(L);
        ud->L = nullptr;
    }
}

static int lua_thread_send(lua_State* L) {
    void* p = lua_touserdata(L, 1);
    int msg = static_cast<int>(lua_tonumber(L, 2));
    const char* sys = lua_tostring(L, 3);
    const char* name = lua_tostring(L, 4);
    double idx = lua_tonumber(L, 5);
    double val = lua_tonumber(L, 6);
    lua_pushboolean(L, ThreadSendMessage(p, msg, sys, name, idx, val) ? 1 : 0);
    return 1;
}

static int lua_thread_avail(lua_State* L) {
    void* p = lua_touserdata(L, 1);
    lua_pushnumber(L, ThreadReadAvailable(p));
    return 1;
}

static int lua_thread_recv(lua_State* L) {
    void* p = lua_touserdata(L, 1);
    thread_msg m = ThreadRecvMessage(p);
    lua_createtable(L, 0, 5);
    lua_pushnumber(L, m.message);     lua_setfield(L, -2, "message");
    lua_pushstring(L, m.system_name); lua_setfield(L, -2, "system_name");
    lua_pushstring(L, m.name);        lua_setfield(L, -2, "name");
    lua_pushnumber(L, m.index);       lua_setfield(L, -2, "index");
    lua_pushnumber(L, m.value);       lua_setfield(L, -2, "value");
    return 1;
}

std::shared_ptr<ThreadUserData> CreateTrainWorker(
    double curtime,
    const std::vector<std::pair<std::string, std::string>>& lua_files,
    const std::vector<std::pair<std::string, std::string>>& load_systems
) {
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    lua_pushboolean(L, 1);
    lua_setglobal(L, "TURBOSTROI");
    lua_pushcfunction(L, shared_print);
    lua_setglobal(L, "print");
    lua_pushcfunction(L, thread_recvmessages);
    lua_setglobal(L, "RecvMessages");
    lua_pushcfunction(L, lua_thread_send);
    lua_setglobal(L, "_TS_Send");
    lua_pushcfunction(L, lua_thread_avail);
    lua_setglobal(L, "_TS_Avail");
    lua_pushcfunction(L, lua_thread_recv);
    lua_setglobal(L, "_TS_Recv");

    const char* ffi_shim =
        "local _ts_tbl = { ThreadSendMessage = _TS_Send, ThreadReadAvailable = _TS_Avail, ThreadRecvMessage = _TS_Recv }\n"
        "local _ffi_tbl = { cdef = function() end, string = function(s) return tostring(s or '') end, load = function() return _ts_tbl end }\n"
        "function require(name) if name == 'ffi' then return _ffi_tbl end return nil end\n";
    luaL_dostring(L, ffi_shim);

    for (const auto& f : lua_files) {
        if (f.second.empty()) continue;
        if (luaL_loadbuffer(L, f.second.c_str(), f.second.size(), f.first.c_str()) != 0 || lua_pcall(L, 0, LUA_MULTRET, 0) != 0) {
            const char* err = lua_tostring(L, -1);
            if (err) PushPrint(std::string("[Turbostroi Load] ") + err + "\n");
            lua_pop(L, 1);
        }
    }

    lua_getglobal(L, "LoadSystems");
    if (lua_istable(L, -1)) {
        for (const auto& req : load_systems) {
            lua_pushstring(L, req.second.c_str());
            lua_setfield(L, -2, req.first.c_str());
        }
    }
    lua_pop(L, 1);

    lua_getglobal(L, "Initialize");
    if (lua_isfunction(L, -1)) {
        if (lua_pcall(L, 0, 0, 0) != 0) {
            const char* err = lua_tostring(L, -1);
            if (err) PushPrint(std::string("[Turbostroi Init] ") + err + "\n");
            lua_pop(L, 1);
        }
    } else {
        lua_pop(L, 1);
    }

    auto ud = std::make_shared<ThreadUserData>();
    ud->current_time = curtime;
    ud->L = L;

    lua_pushlightuserdata(L, ud.get());
    lua_setglobal(L, "_userdata");

    ud->worker_thread = std::thread(ThreadSimulation, ud);
    return ud;
}

void StopTrainWorker(const std::shared_ptr<ThreadUserData>& ud) {
    if (!ud) return;
    {
        std::lock_guard<std::mutex> lk(ud->mtx_wake);
        ud->finished.store(true);
    }
    ud->cv_wake.notify_all();
    if (ud->worker_thread.joinable()) {
        ud->worker_thread.join();
    }
}
