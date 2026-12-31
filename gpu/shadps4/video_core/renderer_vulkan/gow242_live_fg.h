// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

namespace Vulkan {
// Owned by the present thread. Android replaces the INI atomically.
struct LiveFg242 {
    using Clock = std::chrono::steady_clock;
    Clock::time_point next{};
    struct stat previous{};
    unsigned value = Parse(std::getenv("GOW208_ZEROFG"));
    static unsigned Parse(const char* s) {
        return s && s[0]>='2' && s[0]<='4' && !s[1] ? unsigned(s[0]-'0') : 1u;
    }
    unsigned Read(Clock::time_point now = Clock::now()) {
        if (now < next) return value;
        next = now + std::chrono::milliseconds(250);
        if (std::getenv("GOW3_PRECOMPILE_ONLY")) return value = 1;
        const char* path = std::getenv("GOW3_CONFIG");
        struct stat info{};
        if (!path || stat(path,&info) ||
            (info.st_ino==previous.st_ino && info.st_size==previous.st_size &&
             info.st_mtim.tv_sec==previous.st_mtim.tv_sec &&
             info.st_mtim.tv_nsec==previous.st_mtim.tv_nsec)) return value;
        auto* file = std::fopen(path,"r");
        if (!file) return value;
        constexpr char key[] = "gow2018_zerofg=";
        unsigned selected = 1;
        char line[512];
        while (std::fgets(line,sizeof(line),file)) {
            if (std::strncmp(line,key,sizeof(key)-1)) continue;
            line[std::strcspn(line,"\r\n")] = 0;
            selected = Parse(line+sizeof(key)-1);
        }
        if (!std::ferror(file)) {
            previous = info;
            value = selected;
        }
        std::fclose(file);
        return value;
    }
};
}
