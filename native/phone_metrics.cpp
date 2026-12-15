// SPDX-License-Identifier: GPL-3.0-or-later
// Android/ARM64 telemetry. Power-supply values are kept in their native units:
// OEM battery drivers and external charging need separate power calibration.
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
std::atomic<bool> stopping=false;
void stop(int) { stopping=true; }
std::optional<std::int64_t> number(const std::string &path) {
    std::ifstream input(path); std::int64_t value;
    if (!(input>>value)) return {};
    return value;
}
std::string text(const std::string &path) {
    std::ifstream input(path); std::string value; std::getline(input,value); return value;
}
std::string quote(const std::string &value) {
    std::string result="\"";
    for (unsigned char c:value) { if (c=='"' || c=='\\') result+='\\'; if (c>=32) result+=static_cast<char>(c); }
    return result+'"';
}
void field(const char *name,const std::optional<std::int64_t> &value) {
    std::cout<<",\""<<name<<"\":"; if(value) std::cout<<*value; else std::cout<<"null";
}
}
int main(int argc,char **argv) {
    try {
        int seconds=argc==2?std::stoi(argv[1]):1200;
        if (argc>2 || seconds<1 || seconds>1800) return 2;
        std::signal(SIGINT,stop); std::signal(SIGTERM,stop);
        std::vector<std::pair<std::string,std::string>> thermals;
        std::error_code error;
        for (const auto &entry:std::filesystem::directory_iterator("/sys/class/thermal",error)) {
            if (entry.path().filename().string().starts_with("thermal_zone"))
                thermals.emplace_back(text((entry.path()/"type").string()),(entry.path()/"temp").string());
        }
        const auto began=std::chrono::steady_clock::now();
        for (int sample=0;sample<seconds && !stopping;++sample) {
            auto time=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            std::cout<<"{\"monotonic_ns\":"<<time<<",\"sample\":"<<sample;
            field("gpu_clock_hz",number("/sys/class/kgsl/kgsl-3d0/gpuclk"));
            field("gpu_temperature_raw",number("/sys/class/kgsl/kgsl-3d0/temp"));
            field("battery_current_raw",number("/sys/class/power_supply/battery/current_now"));
            field("battery_voltage_raw",number("/sys/class/power_supply/battery/voltage_now"));
            field("battery_temperature_raw",number("/sys/class/power_supply/battery/temp"));
            field("battery_power_raw",number("/sys/class/power_supply/battery/power_now"));
            field("battery_capacity_percent",number("/sys/class/power_supply/battery/capacity"));
            std::cout<<",\"battery_status\":"<<quote(text("/sys/class/power_supply/battery/status"));
            auto busy=text("/sys/class/kgsl/kgsl-3d0/gpubusy"); std::istringstream parsed(busy);
            std::int64_t used=0,total=0;
            if(parsed>>used>>total) std::cout<<",\"gpu_busy_raw\":["<<used<<','<<total<<']';
            std::cout<<",\"cpu_clock_khz\":[";
            for(int core=0;core<8;++core) {
                if(core) std::cout<<',';
                auto frequency=number("/sys/devices/system/cpu/cpu"+std::to_string(core)+"/cpufreq/scaling_cur_freq");
                if(frequency) std::cout<<*frequency; else std::cout<<"null";
            }
            std::cout<<"],\"thermal\":[";
            bool first=true;
            for(const auto &[name,path]:thermals) if(auto temperature=number(path)) {
                if(!first) std::cout<<',';
                first=false;
                std::cout<<"{\"name\":"<<quote(name)<<",\"raw\":"<<*temperature<<'}';
            }
            std::cout<<"]}"<<std::endl;
            std::this_thread::sleep_until(began+std::chrono::seconds(sample+1));
        }
        return 0;
    } catch (const std::exception &error) { std::cerr<<"Phone metrics: "<<error.what()<<'\n'; return 1; }
}
