#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

extern "C" {
typedef struct {
    int message;
    char system_name[64];
    char name[64];
    double index;
    double value;
} thread_msg;
}

struct ThreadUserData {
    double current_time = 0.0;
    void* L = nullptr;
    std::atomic<bool> finished{false};

    std::mutex mtx_wake;
    std::condition_variable cv_wake;
    std::thread worker_thread;

    std::mutex mtx_to_sim;
    std::deque<thread_msg> thread_to_sim;

    std::mutex mtx_to_thread;
    std::deque<thread_msg> sim_to_thread;
};

extern std::atomic<double> g_target_time;
extern std::atomic<bool>   g_has_external_time;
extern std::atomic<double> g_rate;
extern std::atomic<int>    g_sim_affinity;

extern std::mutex g_print_mtx;
extern std::deque<std::string> g_print_queue;
void PushPrint(const std::string& s);

std::shared_ptr<ThreadUserData> CreateTrainWorker(
    double curtime,
    const std::vector<std::pair<std::string, std::string>>& lua_files,
    const std::vector<std::pair<std::string, std::string>>& load_systems
);

void StopTrainWorker(const std::shared_ptr<ThreadUserData>& ud);
