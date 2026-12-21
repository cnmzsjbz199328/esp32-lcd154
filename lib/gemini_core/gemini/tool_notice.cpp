/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c core/tool_notice.cpp.
 */
#include "tool_dispatcher.h"
#include <cstdio>
#include <cstring>

namespace gemini {

namespace {

bool same(const char* a, const char* b)
{
    return std::strcmp(a, b) == 0;
}

void describeSetting(const ToolResult& result, char* out, std::size_t size)
{
    const char* setting = result.text("setting");
    const int after     = result.number("after");
    const bool lowest   = result.reason && same(result.reason, "already_minimum");
    const bool at_limit = same(result.status, "at_limit");
    const char* name    = same(setting, "volume") ? "音量" : "亮度";
    if (at_limit) {
        std::snprintf(out, size, "已经是%s%s", lowest ? "最低" : "最高", name);
    } else if (result.changed) {
        std::snprintf(out, size, "%s %d%% → %d%%", name, result.number("before"), after);
    } else {
        std::snprintf(out, size, "当前%s %d%%", name, after);
    }
}

}  // namespace

void describeTool(const char* name, const ToolResult& result, char* out, std::size_t size)
{
    const char* reason = result.reason ? result.reason : "";
    if (!same(result.status, "ok") && !same(result.status, "at_limit")) {
        if (same(reason, "scan_failed")) {
            std::snprintf(out, size, "搜索 WiFi 失败");
        } else {
            std::snprintf(out, size, "没有执行：设备未作改动");
        }
    } else if (result.text("setting")[0]) {
        describeSetting(result, out, size);
    } else if (same(name, "scan_wifi")) {
        std::snprintf(out, size, "附近找到 %d 个 WiFi", result.number("count"));
    } else if (same(name, "offer_choices")) {
        std::snprintf(out, size, "列出 %d 个选项，等你挑选", result.number("count"));
    } else if (same(name, "open_app") || same(name, "choose")) {
        if (result.text("query")[0]) {
            std::snprintf(out, size, "打开 %s 搜索「%s」", result.text("app"), result.text("query"));
        } else {
            std::snprintf(out, size, "打开 %s", result.text("app"));
        }
    } else {
        std::snprintf(out, size, "已读取设备信息");
    }
}

}  // namespace gemini
