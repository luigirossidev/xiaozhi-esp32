#include "problem_log.h"

#include "rome_time.h"
#include "settings.h"

#include <cJSON.h>
#include <esp_log.h>

#include <cstdio>
#include <mutex>

namespace problem_log {

namespace {

const char* TAG = "Problem";
const char* kNamespace = "peppe";
// NVS keys, at most 15 characters.
const char* kBootKey = "boot_count";
const char* kTextKey = "prob_text";
const char* kBootOfProblemKey = "prob_boot";
const char* kTimeKey = "prob_time";
constexpr size_t kMaxText = 160;

std::mutex mutex;
int32_t boot = 0;
std::string last_saved;  // what NVS holds, to skip repeats

}  // namespace

void Init()
{
    std::lock_guard<std::mutex> lock(mutex);
    Settings settings(kNamespace, true);
    boot = settings.GetInt(kBootKey, 0) + 1;
    settings.SetInt(kBootKey, boot);
    last_saved = settings.GetString(kTextKey);
    if (!last_saved.empty()) {
        ESP_LOGW(TAG, "Last problem (boot %ld of %ld, %s): %s",
                 static_cast<long>(settings.GetInt(kBootOfProblemKey, 0)), static_cast<long>(boot),
                 settings.GetString(kTimeKey, "time unknown").c_str(), last_saved.c_str());
    }
}

void Record(const std::string& text)
{
    std::string trimmed = text.substr(0, kMaxText);
    std::lock_guard<std::mutex> lock(mutex);
    if (trimmed.empty() || trimmed == last_saved) {
        return;
    }
    clock_face::Time now;
    rome_time::Now(now);
    char when[16] = "";
    if (now.valid) {
        snprintf(when, sizeof(when), "%02d/%02d %02d:%02d", now.day, now.month, now.hour,
                 now.minute);
    }
    Settings settings(kNamespace, true);
    settings.SetString(kTextKey, trimmed);
    settings.SetInt(kBootOfProblemKey, boot);
    settings.SetString(kTimeKey, when);
    last_saved = trimmed;
    ESP_LOGW(TAG, "Recorded: %s", trimmed.c_str());
}

std::string ToJson()
{
    std::lock_guard<std::mutex> lock(mutex);
    Settings settings(kNamespace);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "boot", boot);
    std::string text = settings.GetString(kTextKey);
    if (text.empty()) {
        cJSON_AddNullToObject(root, "problem");
    } else {
        cJSON* problem = cJSON_AddObjectToObject(root, "problem");
        cJSON_AddNumberToObject(problem, "boot", settings.GetInt(kBootOfProblemKey, 0));
        cJSON_AddStringToObject(problem, "time", settings.GetString(kTimeKey).c_str());
        cJSON_AddStringToObject(problem, "text", text.c_str());
    }
    char* printed = cJSON_PrintUnformatted(root);
    std::string json = printed != nullptr ? printed : "{}";
    cJSON_free(printed);
    cJSON_Delete(root);
    return json;
}

void Clear()
{
    std::lock_guard<std::mutex> lock(mutex);
    Settings settings(kNamespace, true);
    settings.EraseKey(kTextKey);
    settings.EraseKey(kBootOfProblemKey);
    settings.EraseKey(kTimeKey);
    last_saved.clear();
}

}  // namespace problem_log
