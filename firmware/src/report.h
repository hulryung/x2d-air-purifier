// 프린터가 보내는 JSON에서 필요한 값만 꺼냅니다. X2D는 바뀐 값만 보낼 때도 있어서, 없는 값은 그대로 둡니다.
#pragma once
#include <ArduinoJson.h>
#include "logic.h"

struct Report {
  Job job = Job::Unknown;
  float bedTarget = 0;
  int chamber = -1;
};

template <typename Input>
bool readReport(Input& json, size_t len, Report& out) {
  JsonDocument filter;
  filter["print"]["gcode_state"] = true;
  filter["print"]["bed_target_temper"] = true;
  filter["print"]["device"]["bed"]["info"]["temp"] = true;
  filter["print"]["device"]["ctc"]["info"]["temp"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, json, len, DeserializationOption::Filter(filter), DeserializationOption::NestingLimit(16))) return false;
  JsonObjectConst p = doc["print"];
  if (p.isNull()) return false;
  const Job j = jobFrom(p["gcode_state"] | "");
  if (j != Job::Unknown) out.job = j;
  if (p["device"]["bed"]["info"]["temp"].is<uint32_t>()) out.bedTarget = p["device"]["bed"]["info"]["temp"].as<uint32_t>() >> 16;
  else if (p["bed_target_temper"].is<float>()) out.bedTarget = p["bed_target_temper"].as<float>();
  if (p["device"]["ctc"]["info"]["temp"].is<uint32_t>()) out.chamber = p["device"]["ctc"]["info"]["temp"].as<uint32_t>() & 0xFFFF;
  return true;
}
