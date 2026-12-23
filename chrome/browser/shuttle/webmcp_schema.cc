// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/shuttle/webmcp_schema.h"

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "base/containers/fixed_flat_set.h"
#include "base/strings/string_util.h"

namespace shuttle {

namespace {

constexpr int kMaxDepth = 8;
constexpr size_t kMaxTextBytes = 512;
constexpr size_t kMaxPropertyName = 64;
constexpr size_t kMaxEnumValues = 256;

constexpr auto kTypes = base::MakeFixedFlatSet<std::string_view>(
    {"array", "boolean", "integer", "null", "number", "object", "string"});
constexpr auto kNumbers = base::MakeFixedFlatSet<std::string_view>(
    {"exclusiveMaximum", "exclusiveMinimum", "maximum", "minimum"});
constexpr auto kCounts = base::MakeFixedFlatSet<std::string_view>(
    {"maxItems", "maxLength", "maxProperties", "minItems", "minLength",
     "minProperties"});

constexpr auto kFormats = base::MakeFixedFlatSet<std::string_view>(
    {"date", "date-time", "duration", "email", "hostname", "ipv4", "ipv6",
     "time", "uri", "uuid"});

bool IsScalar(const base::Value& value) {
  return !value.is_dict() && !value.is_list() && !value.is_blob();
}

bool IsPropertyName(std::string_view name) {
  return !name.empty() && name.size() <= kMaxPropertyName &&
         std::ranges::all_of(name, [](char c) {
           return base::IsAsciiAlphaNumeric(c) || c == '_' || c == '.' ||
                  c == '-';
         });
}

bool IsType(const base::Value& value) {
  if (value.is_string()) {
    return kTypes.contains(value.GetString());
  }
  if (!value.is_list() || value.GetList().empty()) {
    return false;
  }
  std::set<std::string> seen;
  return std::ranges::all_of(value.GetList(), [&seen](const base::Value& t) {
    return t.is_string() && kTypes.contains(t.GetString()) &&
           seen.insert(t.GetString()).second;
  });
}

std::optional<base::DictValue> Reduce(const base::DictValue& schema,
                                      int depth) {
  if (depth > kMaxDepth) {
    return std::nullopt;
  }
  base::DictValue out;
  for (const auto [key, value] : schema) {
    if (key == "type") {
      if (!IsType(value)) {
        return std::nullopt;
      }
      out.Set(key, value.Clone());
    } else if (key == "title" || key == "description") {
      if (!value.is_string()) {
        return std::nullopt;
      }
      out.Set(key,
              base::TruncateUTF8ToByteSize(value.GetString(), kMaxTextBytes));
    } else if (key == "format") {
      if (value.is_string() && kFormats.contains(value.GetString())) {
        out.Set(key, value.Clone());
      }
    } else if (key == "properties") {
      if (!value.is_dict()) {
        return std::nullopt;
      }
      base::DictValue properties;
      for (const auto [name, property] : value.GetDict()) {
        if (!IsPropertyName(name) || !property.is_dict()) {
          return std::nullopt;
        }
        std::optional<base::DictValue> reduced =
            Reduce(property.GetDict(), depth + 1);
        if (!reduced) {
          return std::nullopt;
        }
        properties.Set(name, std::move(*reduced));
      }
      out.Set(key, std::move(properties));
    } else if (key == "required") {
      std::set<std::string> seen;
      if (!value.is_list() ||
          !std::ranges::all_of(value.GetList(), [&](const base::Value& name) {
            return name.is_string() && seen.insert(name.GetString()).second;
          })) {
        return std::nullopt;
      }
      out.Set(key, value.Clone());
    } else if (key == "items" || key == "additionalProperties") {
      if (key == "additionalProperties" && value.is_bool()) {
        out.Set(key, value.Clone());
        continue;
      }
      std::optional<base::DictValue> reduced =
          value.is_dict() ? Reduce(value.GetDict(), depth + 1) : std::nullopt;
      if (!reduced) {
        return std::nullopt;
      }
      out.Set(key, std::move(*reduced));
    } else if (key == "anyOf" || key == "oneOf" || key == "allOf") {
      if (depth == 0 || !value.is_list() || value.GetList().empty()) {
        return std::nullopt;
      }
      base::ListValue options;
      for (const base::Value& option : value.GetList()) {
        std::optional<base::DictValue> reduced =
            option.is_dict() ? Reduce(option.GetDict(), depth + 1)
                             : std::nullopt;
        if (!reduced) {
          return std::nullopt;
        }
        options.Append(std::move(*reduced));
      }
      out.Set(key, std::move(options));
    } else if (key == "enum") {
      if (!value.is_list() || value.GetList().empty() ||
          value.GetList().size() > kMaxEnumValues ||
          !std::ranges::all_of(value.GetList(), IsScalar)) {
        return std::nullopt;
      }
      base::ListValue unique;
      for (const base::Value& option : value.GetList()) {
        if (!std::ranges::contains(unique, option)) {
          unique.Append(option.Clone());
        }
      }
      out.Set(key, std::move(unique));
    } else if (key == "const" || key == "default") {
      if (IsScalar(value)) {
        out.Set(key, value.Clone());
      }
    } else if (key == "uniqueItems") {
      if (!value.is_bool()) {
        return std::nullopt;
      }
      out.Set(key, value.Clone());
    } else if (kNumbers.contains(key)) {
      if (!value.is_int() && !value.is_double()) {
        return std::nullopt;
      }
      out.Set(key, value.Clone());
    } else if (kCounts.contains(key)) {
      if (!value.is_int() || value.GetInt() < 0) {
        return std::nullopt;
      }
      out.Set(key, value.Clone());
    } else if (key == "$ref" || key == "$dynamicRef") {
      return std::nullopt;
    }
    // Anything else (pattern, $schema, vendor keywords) is dropped.
  }
  if (base::ListValue* required = out.FindList("required")) {
    const base::DictValue* properties = out.FindDict("properties");
    required->EraseIf([&](const base::Value& name) {
      return !properties || !properties->contains(name.GetString());
    });
    if (required->empty()) {
      out.Remove("required");
    }
  }
  const base::Value* type = out.Find("type");
  if (type && !out.contains("items") &&
      (type->is_string()
           ? type->GetString() == "array"
           : std::ranges::contains(type->GetList(), base::Value("array")))) {
    // Some model APIs insist on it.
    out.Set("items", base::DictValue());
  }
  return out;
}

}  // namespace

std::optional<base::DictValue> SafeToolSchema(const base::DictValue& schema) {
  std::optional<base::DictValue> reduced = Reduce(schema, 0);
  if (!reduced) {
    return std::nullopt;
  }
  const base::Value* type = reduced->Find("type");
  if (!type) {
    reduced->Set("type", "object");
  } else if (!type->is_string() || type->GetString() != "object") {
    return std::nullopt;
  }
  return reduced;
}

}  // namespace shuttle
