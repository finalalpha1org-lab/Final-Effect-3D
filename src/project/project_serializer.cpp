// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Final Effect 3D Contributors

#include "finaleffect/project/project.hpp"
#include "finaleffect/project/binary_asset.hpp"
#include "finaleffect/project/json.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace finaleffect::project {

namespace {

JsonValue encodeVec2(const math::Vec2& v) {
    return JsonArray{JsonValue(static_cast<double>(v.x)), JsonValue(static_cast<double>(v.y))};
}

JsonValue encodeVec3(const math::Vec3& v) {
    return JsonArray{
        JsonValue(static_cast<double>(v.x)),
        JsonValue(static_cast<double>(v.y)),
        JsonValue(static_cast<double>(v.z)),
    };
}

JsonValue encodeQuat(const math::Quat& q) {
    return JsonArray{
        JsonValue(static_cast<double>(q.x)),
        JsonValue(static_cast<double>(q.y)),
        JsonValue(static_cast<double>(q.z)),
        JsonValue(static_cast<double>(q.w)),
    };
}

void appendExtraFields(JsonValue& target_obj, const JsonObject& extra) {
    for (const auto& [k, v] : extra) {
        if (target_obj.findKey(k) == nullptr) {
            target_obj.setKey(k, v);
        }
    }
}

void captureUnknownFields(
    const JsonValue& source_obj,
    std::initializer_list<std::string_view> known_keys,
    std::string_view scope_label,
    JsonObject& out_extra,
    std::vector<std::string>* out_warnings) {
    if (!source_obj.isObject()) {
        return;
    }
    const std::unordered_set<std::string_view> known(known_keys.begin(), known_keys.end());
    for (const auto& [k, v] : source_obj.asObject()) {
        if (!known.contains(k)) {
            out_extra.emplace_back(k, v);
            if (out_warnings != nullptr) {
                out_warnings->push_back(
                    "Preserved unrecognized field '" + std::string(scope_label) + "." + k + "'");
            }
        }
    }
}

core::Result<std::uint64_t> decodeUint64(const JsonValue* val, std::string_view field_name) {
    if (val == nullptr || !val->isNumber()) {
        return core::Result<std::uint64_t>::fail(
            core::ErrorCode::ValidationError,
            "Expected non-negative integer field",
            std::string(field_name));
    }
    const double d = val->asNumber();
    if (!std::isfinite(d) || d < 0.0 || d > 9007199254740991.0 || std::floor(d) != d) {
        return core::Result<std::uint64_t>::fail(
            core::ErrorCode::ValidationError,
            "Field must be an exact non-negative integer",
            std::string(field_name));
    }
    return core::Result<std::uint64_t>::ok(static_cast<std::uint64_t>(d));
}

core::Result<float> decodeFloat(const JsonValue* val, std::string_view field_name) {
    if (val == nullptr || !val->isNumber()) {
        return core::Result<float>::fail(
            core::ErrorCode::ValidationError,
            "Expected numeric field",
            std::string(field_name));
    }
    const double d = val->asNumber();
    if (!std::isfinite(d) || std::fabs(d) > static_cast<double>(std::numeric_limits<float>::max())) {
        return core::Result<float>::fail(
            core::ErrorCode::ValidationError,
            "Numeric field out of 32-bit float range",
            std::string(field_name));
    }
    return core::Result<float>::ok(static_cast<float>(d));
}

core::Result<math::Vec2> decodeVec2(const JsonValue* val, std::string_view field_name) {
    if (val == nullptr || !val->isArray() || val->asArray().size() != 2) {
        return core::Result<math::Vec2>::fail(
            core::ErrorCode::ValidationError,
            "Expected 2-element numeric array",
            std::string(field_name));
    }
    const auto& a = val->asArray();
    auto x = decodeFloat(&a[0], field_name);
    auto y = decodeFloat(&a[1], field_name);
    if (!x) return x.error();
    if (!y) return y.error();
    return core::Result<math::Vec2>::ok(math::Vec2{x.value(), y.value()});
}

core::Result<math::Vec3> decodeVec3(const JsonValue* val, std::string_view field_name) {
    if (val == nullptr || !val->isArray() || val->asArray().size() != 3) {
        return core::Result<math::Vec3>::fail(
            core::ErrorCode::ValidationError,
            "Expected 3-element numeric array",
            std::string(field_name));
    }
    const auto& a = val->asArray();
    auto x = decodeFloat(&a[0], field_name);
    auto y = decodeFloat(&a[1], field_name);
    auto z = decodeFloat(&a[2], field_name);
    if (!x) return x.error();
    if (!y) return y.error();
    if (!z) return z.error();
    return core::Result<math::Vec3>::ok(math::Vec3{x.value(), y.value(), z.value()});
}

core::Result<math::Quat> decodeQuat(const JsonValue* val, std::string_view field_name) {
    if (val == nullptr || !val->isArray() || val->asArray().size() != 4) {
        return core::Result<math::Quat>::fail(
            core::ErrorCode::ValidationError,
            "Expected 4-element quaternion array [x, y, z, w]",
            std::string(field_name));
    }
    const auto& a = val->asArray();
    auto x = decodeFloat(&a[0], field_name);
    auto y = decodeFloat(&a[1], field_name);
    auto z = decodeFloat(&a[2], field_name);
    auto w = decodeFloat(&a[3], field_name);
    if (!x) return x.error();
    if (!y) return y.error();
    if (!z) return z.error();
    if (!w) return w.error();
    const math::Quat q{x.value(), y.value(), z.value(), w.value()};
    const float len_sq = q.lengthSquared();
    if (len_sq <= math::kStrictEpsilon * math::kStrictEpsilon) {
        return core::Result<math::Quat>::fail(
            core::ErrorCode::ValidationError,
            "Quaternion length must be non-zero",
            std::string(field_name));
    }
    if (std::fabs(len_sq - 1.0f) <= 1.0e-5f) {
        return core::Result<math::Quat>::ok(q);
    }
    return core::Result<math::Quat>::ok(q.normalized());
}

core::Result<std::vector<std::uint32_t>> decodeUint32Array(
    const JsonValue* val,
    std::string_view field_name) {
    if (val == nullptr || !val->isArray()) {
        return core::Result<std::vector<std::uint32_t>>::fail(
            core::ErrorCode::ValidationError,
            "Expected integer array",
            std::string(field_name));
    }
    std::vector<std::uint32_t> out;
    out.reserve(val->asArray().size());
    for (const auto& entry : val->asArray()) {
        auto v = decodeUint64(&entry, field_name);
        if (!v) return v.error();
        if (v.value() > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
            return core::Result<std::vector<std::uint32_t>>::fail(
                core::ErrorCode::ValidationError,
                "Element index exceeds uint32_t range",
                std::string(field_name));
        }
        out.push_back(static_cast<std::uint32_t>(v.value()));
    }
    return core::Result<std::vector<std::uint32_t>>::ok(std::move(out));
}

JsonArray encodeUint32Array(std::span<const std::uint32_t> values) {
    JsonArray arr;
    arr.reserve(values.size());
    for (const std::uint32_t v : values) {
        arr.emplace_back(static_cast<std::uint64_t>(v));
    }
    return arr;
}

bool isSafeCompanionFilename(std::string_view uri) noexcept {
    if (uri.empty() || uri == "." || uri == "..") {
        return false;
    }
    if (uri.find('/') != std::string_view::npos ||
        uri.find('\\') != std::string_view::npos ||
        uri.find(':') != std::string_view::npos ||
        uri.find("..") != std::string_view::npos) {
        return false;
    }
    return true;
}

std::string_view editModeSlug(scene::EditMode mode) noexcept {
    switch (mode) {
        case scene::EditMode::Object: return "object";
        case scene::EditMode::Vertex: return "vertex";
        case scene::EditMode::Edge:   return "edge";
        case scene::EditMode::Face:   return "face";
    }
    return "object";
}

core::Result<scene::EditMode> parseEditModeSlug(std::string_view s) {
    if (s == "object") return core::Result<scene::EditMode>::ok(scene::EditMode::Object);
    if (s == "vertex") return core::Result<scene::EditMode>::ok(scene::EditMode::Vertex);
    if (s == "edge")   return core::Result<scene::EditMode>::ok(scene::EditMode::Edge);
    if (s == "face")   return core::Result<scene::EditMode>::ok(scene::EditMode::Face);
    return core::Result<scene::EditMode>::fail(
        core::ErrorCode::ValidationError,
        "Unknown editor_state.edit_mode: " + std::string(s));
}

JsonValue encodeEditableMesh(const scene::EditableMesh& em) {
    JsonValue em_json{JsonObject{}};

    JsonArray verts_arr;
    verts_arr.reserve(em.vertices().size());
    for (const auto& ev : em.vertices()) {
        JsonValue v_obj{JsonObject{}};
        v_obj.setKey("position", encodeVec3(ev.position));
        v_obj.setKey("color", encodeVec3(ev.color));
        verts_arr.push_back(std::move(v_obj));
    }
    em_json.setKey("vertices", std::move(verts_arr));

    JsonArray faces_arr;
    faces_arr.reserve(em.faces().size());
    for (const auto& ef : em.faces()) {
        JsonValue f_obj{JsonObject{}};
        JsonArray corners_arr;
        corners_arr.reserve(ef.corners.size());
        for (const auto& c : ef.corners) {
            JsonValue c_obj{JsonObject{}};
            c_obj.setKey("vertex", static_cast<std::uint64_t>(c.vertex));
            c_obj.setKey("uv", encodeVec2(c.uv));
            corners_arr.push_back(std::move(c_obj));
        }
        f_obj.setKey("corners", std::move(corners_arr));
        f_obj.setKey("color", encodeVec3(ef.color));
        f_obj.setKey("material_id", ef.material_id.value);
        f_obj.setKey("smooth_shading", ef.smooth_shading);
        faces_arr.push_back(std::move(f_obj));
    }
    em_json.setKey("faces", std::move(faces_arr));
    return em_json;
}

core::Result<scene::EditableMesh> decodeEditableMesh(const JsonValue& em_json) {
    if (!em_json.isObject()) {
        return core::Result<scene::EditableMesh>::fail(
            core::ErrorCode::ValidationError,
            "'mesh.editable_mesh' must be an object");
    }
    const auto* verts_val = em_json.findKey("vertices");
    const auto* faces_val = em_json.findKey("faces");
    if (verts_val == nullptr || !verts_val->isArray() || faces_val == nullptr || !faces_val->isArray()) {
        return core::Result<scene::EditableMesh>::fail(
            core::ErrorCode::ValidationError,
            "'mesh.editable_mesh' requires 'vertices' and 'faces' arrays");
    }

    std::vector<scene::EditVertex> edit_verts;
    edit_verts.reserve(verts_val->asArray().size());
    for (const auto& v_json : verts_val->asArray()) {
        if (!v_json.isObject()) {
            return core::Result<scene::EditableMesh>::fail(
                core::ErrorCode::ValidationError,
                "'editable_mesh.vertices[]' entry must be an object");
        }
        auto pos = decodeVec3(v_json.findKey("position"), "editable_mesh.vertex.position");
        if (!pos) return pos.error();
        math::Vec3 col{1.0f, 1.0f, 1.0f};
        if (const auto* col_val = v_json.findKey("color"); col_val != nullptr) {
            auto c_res = decodeVec3(col_val, "editable_mesh.vertex.color");
            if (!c_res) return c_res.error();
            col = c_res.value();
        }
        edit_verts.push_back(scene::EditVertex{.position = pos.value(), .normal = {}, .color = col});
    }

    std::vector<scene::EditFace> edit_faces;
    edit_faces.reserve(faces_val->asArray().size());
    for (const auto& f_json : faces_val->asArray()) {
        if (!f_json.isObject()) {
            return core::Result<scene::EditableMesh>::fail(
                core::ErrorCode::ValidationError,
                "'editable_mesh.faces[]' entry must be an object");
        }
        const auto* corners_val = f_json.findKey("corners");
        if (corners_val == nullptr || !corners_val->isArray()) {
            return core::Result<scene::EditableMesh>::fail(
                core::ErrorCode::ValidationError,
                "'editable_mesh.face.corners' must be an array");
        }
        scene::EditFace ef;
        ef.corners.reserve(corners_val->asArray().size());
        for (const auto& c_json : corners_val->asArray()) {
            if (!c_json.isObject()) {
                return core::Result<scene::EditableMesh>::fail(
                    core::ErrorCode::ValidationError,
                    "'editable_mesh.face.corners[]' must be an object");
            }
            auto v_idx = decodeUint64(c_json.findKey("vertex"), "editable_mesh.corner.vertex");
            auto uv_res = decodeVec2(c_json.findKey("uv"), "editable_mesh.corner.uv");
            if (!v_idx) return v_idx.error();
            if (!uv_res) return uv_res.error();
            if (v_idx.value() > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
                return core::Result<scene::EditableMesh>::fail(
                    core::ErrorCode::ValidationError,
                    "EditableMesh corner vertex index exceeds uint32_t range");
            }
            ef.corners.push_back(scene::FaceCorner{
                .vertex = static_cast<std::uint32_t>(v_idx.value()),
                .uv = uv_res.value(),
            });
        }
        if (const auto* col_val = f_json.findKey("color"); col_val != nullptr) {
            auto c_res = decodeVec3(col_val, "editable_mesh.face.color");
            if (!c_res) return c_res.error();
            ef.color = c_res.value();
        }
        if (const auto* mid_val = f_json.findKey("material_id"); mid_val != nullptr && !mid_val->isNull()) {
            auto m_res = decodeUint64(mid_val, "editable_mesh.face.material_id");
            if (!m_res) return m_res.error();
            ef.material_id = scene::MaterialId{m_res.value()};
        }
        if (const auto* sm_val = f_json.findKey("smooth_shading"); sm_val != nullptr) {
            if (!sm_val->isBool()) {
                return core::Result<scene::EditableMesh>::fail(
                    core::ErrorCode::ValidationError,
                    "'editable_mesh.face.smooth_shading' must be a boolean");
            }
            ef.smooth_shading = sm_val->asBool();
        }
        edit_faces.push_back(std::move(ef));
    }

    scene::EditableMesh result(std::move(edit_verts), std::move(edit_faces));
    auto st = result.validateAndRebuild();
    if (!st) {
        return st.error();
    }
    return core::Result<scene::EditableMesh>::ok(std::move(result));
}

std::string encodeBase64(std::span<const std::uint8_t> data) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2u) / 3u) * 4u);
    std::size_t i = 0;
    while (i + 2u < data.size()) {
        const std::uint32_t triple =
            (static_cast<std::uint32_t>(data[i]) << 16u) |
            (static_cast<std::uint32_t>(data[i + 1u]) << 8u) |
            static_cast<std::uint32_t>(data[i + 2u]);
        out.push_back(kTable[(triple >> 18u) & 0x3Fu]);
        out.push_back(kTable[(triple >> 12u) & 0x3Fu]);
        out.push_back(kTable[(triple >> 6u) & 0x3Fu]);
        out.push_back(kTable[triple & 0x3Fu]);
        i += 3u;
    }
    if (i < data.size()) {
        std::uint32_t triple = static_cast<std::uint32_t>(data[i]) << 16u;
        out.push_back(kTable[(triple >> 18u) & 0x3Fu]);
        if (i + 1u < data.size()) {
            triple |= static_cast<std::uint32_t>(data[i + 1u]) << 8u;
            out.push_back(kTable[(triple >> 12u) & 0x3Fu]);
            out.push_back(kTable[(triple >> 6u) & 0x3Fu]);
            out.push_back('=');
        } else {
            out.push_back(kTable[(triple >> 12u) & 0x3Fu]);
            out.push_back('=');
            out.push_back('=');
        }
    }
    return out;
}

core::Result<std::vector<std::uint8_t>> decodeBase64(std::string_view text) {
    auto charVal = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return static_cast<int>(c - 'A');
        if (c >= 'a' && c <= 'z') return static_cast<int>(c - 'a') + 26;
        if (c >= '0' && c <= '9') return static_cast<int>(c - '0') + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };

    std::vector<std::uint8_t> out;
    out.reserve((text.size() / 4u) * 3u);
    std::uint32_t buf = 0;
    int bits = 0;
    bool pad_seen = false;
    for (const char ch : text) {
        const auto uc = static_cast<unsigned char>(ch);
        if (uc == ' ' || uc == '\n' || uc == '\r' || uc == '\t') {
            continue;
        }
        if (uc == '=') {
            pad_seen = true;
            continue;
        }
        if (pad_seen) {
            return core::Result<std::vector<std::uint8_t>>::fail(
                core::ErrorCode::ValidationError,
                "Invalid Base64 data after '=' padding");
        }
        const int v = charVal(uc);
        if (v < 0) {
            return core::Result<std::vector<std::uint8_t>>::fail(
                core::ErrorCode::ValidationError,
                "Invalid character in Base64 payload");
        }
        buf = (buf << 6u) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((buf >> static_cast<unsigned>(bits)) & 0xFFu));
        }
    }
    return core::Result<std::vector<std::uint8_t>>::ok(std::move(out));
}

JsonValue encodeShadowSettings(const scene::LightShadowSettings& s) {
    JsonValue obj{JsonObject{}};
    obj.setKey("enabled", s.enabled);
    obj.setKey("strength", static_cast<double>(s.strength));
    obj.setKey("quality", std::string(scene::shadowQualitySlug(s.quality)));
    obj.setKey("filter", std::string(scene::shadowFilterModeSlug(s.filter)));
    obj.setKey("bias", static_cast<double>(s.bias));
    obj.setKey("normal_bias", static_cast<double>(s.normal_bias));
    obj.setKey("softness", static_cast<double>(s.softness));
    return obj;
}

core::Status decodeShadowSettings(
    const JsonValue* val,
    scene::LightShadowSettings& out,
    std::string_view prefix) {
    if (val == nullptr || val->isNull()) {
        return core::Status::ok();
    }
    auto makeFieldMsg = [](std::string_view p, std::string_view suffix) {
        std::string msg;
        msg.reserve(p.size() + suffix.size() + 2);
        msg.push_back('\'');
        msg.append(p);
        msg.append(suffix);
        return msg;
    };
    if (!val->isObject()) {
        return core::Status::fail(
            core::ErrorCode::ValidationError,
            makeFieldMsg(prefix, ".shadow' must be an object"));
    }
    if (const auto* en = val->findKey("enabled"); en != nullptr) {
        if (!en->isBool()) {
            return core::Status::fail(
                core::ErrorCode::ValidationError,
                makeFieldMsg(prefix, ".shadow.enabled' must be a boolean"));
        }
        out.enabled = en->asBool();
    }
    if (const auto* st = val->findKey("strength"); st != nullptr) {
        auto v = decodeFloat(st, std::string(prefix) + ".shadow.strength");
        if (!v) return v.error();
        out.strength = v.value();
    }
    if (const auto* ql = val->findKey("quality"); ql != nullptr) {
        if (!ql->isString()) {
            return core::Status::fail(
                core::ErrorCode::ValidationError,
                makeFieldMsg(prefix, ".shadow.quality' must be a string"));
        }
        const auto parsed_q = scene::parseShadowQualitySlug(ql->asString());
        if (!parsed_q.has_value()) {
            return core::Status::fail(
                core::ErrorCode::ValidationError,
                "Unknown shadow quality: " + ql->asString());
        }
        out.quality = parsed_q.value();
    }
    if (const auto* fl = val->findKey("filter"); fl != nullptr) {
        if (!fl->isString()) {
            return core::Status::fail(
                core::ErrorCode::ValidationError,
                makeFieldMsg(prefix, ".shadow.filter' must be a string"));
        }
        const auto parsed_f = scene::parseShadowFilterModeSlug(fl->asString());
        if (!parsed_f.has_value()) {
            return core::Status::fail(
                core::ErrorCode::ValidationError,
                "Unknown shadow filter: " + fl->asString());
        }
        out.filter = parsed_f.value();
    }
    if (const auto* bi = val->findKey("bias"); bi != nullptr) {
        auto v = decodeFloat(bi, std::string(prefix) + ".shadow.bias");
        if (!v) return v.error();
        out.bias = v.value();
    }
    if (const auto* nb = val->findKey("normal_bias"); nb != nullptr) {
        auto v = decodeFloat(nb, std::string(prefix) + ".shadow.normal_bias");
        if (!v) return v.error();
        out.normal_bias = v.value();
    }
    if (const auto* sf = val->findKey("softness"); sf != nullptr) {
        auto v = decodeFloat(sf, std::string(prefix) + ".shadow.softness");
        if (!v) return v.error();
        out.softness = v.value();
    }
    return out.validate();
}

JsonValue encodeLightLinking(const scene::LightLinkingSettings& link) {
    JsonValue obj{JsonObject{}};
    obj.setKey("mode", std::string(scene::lightLinkModeSlug(link.mode)));
    obj.setKey("include_descendants", link.include_descendants);
    std::vector<std::uint64_t> sorted_ids;
    sorted_ids.reserve(link.linked_objects.size());
    for (const auto id : link.linked_objects) {
        if (id.isValid()) {
            sorted_ids.push_back(id.value);
        }
    }
    std::sort(sorted_ids.begin(), sorted_ids.end());
    sorted_ids.erase(std::unique(sorted_ids.begin(), sorted_ids.end()), sorted_ids.end());

    JsonArray arr;
    arr.reserve(sorted_ids.size());
    for (const auto raw_id : sorted_ids) {
        arr.emplace_back(raw_id);
    }
    obj.setKey("object_ids", std::move(arr));
    return obj;
}

core::Status decodeLightLinking(
    const JsonValue* val,
    scene::LightLinkingSettings& out,
    std::string_view prefix) {
    if (val == nullptr || val->isNull()) {
        return core::Status::ok();
    }
    auto makeFieldMsg = [](std::string_view p, std::string_view suffix) {
        std::string msg;
        msg.reserve(p.size() + suffix.size() + 2);
        msg.push_back('\'');
        msg.append(p);
        msg.append(suffix);
        return msg;
    };
    if (!val->isObject()) {
        return core::Status::fail(
            core::ErrorCode::ValidationError,
            makeFieldMsg(prefix, ".linking' must be an object"));
    }
    if (const auto* md = val->findKey("mode"); md != nullptr) {
        if (!md->isString()) {
            return core::Status::fail(
                core::ErrorCode::ValidationError,
                makeFieldMsg(prefix, ".linking.mode' must be a string"));
        }
        const auto parsed_m = scene::parseLightLinkModeSlug(md->asString());
        if (!parsed_m.has_value()) {
            return core::Status::fail(
                core::ErrorCode::ValidationError,
                "Unknown light linking mode: " + md->asString());
        }
        out.mode = parsed_m.value();
    }
    if (const auto* inc_d = val->findKey("include_descendants"); inc_d != nullptr) {
        if (!inc_d->isBool()) {
            return core::Status::fail(
                core::ErrorCode::ValidationError,
                makeFieldMsg(prefix, ".linking.include_descendants' must be a boolean"));
        }
        out.include_descendants = inc_d->asBool();
    }
    out.linked_objects.clear();
    if (const auto* ids = val->findKey("object_ids"); ids != nullptr && !ids->isNull()) {
        if (!ids->isArray()) {
            return core::Status::fail(
                core::ErrorCode::ValidationError,
                makeFieldMsg(prefix, ".linking.object_ids' must be an array"));
        }
        for (const auto& entry : ids->asArray()) {
            auto id_res = decodeUint64(&entry, std::string(prefix) + ".linking.object_ids[]");
            if (!id_res) return id_res.error();
            if (id_res.value() != 0) {
                out.linked_objects.push_back(scene::ObjectId{id_res.value()});
            }
        }
        out.normalize();
    }
    return core::Status::ok();
}

core::Result<std::string> serializeDocumentImpl(
    const ProjectDocument& document,
    std::string_view binary_bundle_uri,
    BinaryAssetBuilder* binary_builder,
    bool prefer_external_hdri_paths,
    bool pretty) {
    JsonValue root{JsonObject{}};
    root.setKey("format", std::string(ProjectSerializer::kFormatIdentifier));

    JsonValue schema_ver{JsonObject{}};
    schema_ver.setKey("major", static_cast<std::uint64_t>(core::kProjectSchemaMajor));
    schema_ver.setKey("minor", static_cast<std::uint64_t>(core::kProjectSchemaMinor));
    root.setKey("schema_version", std::move(schema_ver));
    root.setKey("coordinate_system", std::string(ProjectSerializer::kCoordinateSystem));

    JsonValue meta{JsonObject{}};
    meta.setKey("project_name", document.metadata.project_name);
    meta.setKey("author", document.metadata.author);
    meta.setKey("description", document.metadata.description);
    meta.setKey("engine_version", document.metadata.engine_version);
    appendExtraFields(meta, document.preserved_fields.metadata_extra);
    root.setKey("metadata", std::move(meta));

    JsonValue scene_json{JsonObject{}};
    scene_json.setKey("name", document.scene.name());
    scene_json.setKey("active_camera_id", document.scene.activeCamera().value);

    // 1. Sort and serialize PBR materials deterministically by MaterialId.
    std::vector<const scene::PbrMaterial*> sorted_materials;
    sorted_materials.reserve(document.scene.materials().size());
    for (const auto& mat : document.scene.materials()) {
        sorted_materials.push_back(&mat);
    }
    std::sort(sorted_materials.begin(), sorted_materials.end(), [](const auto* a, const auto* b) {
        return a->id < b->id;
    });

    JsonArray materials_arr;
    materials_arr.reserve(sorted_materials.size());
    for (const auto* mat : sorted_materials) {
        JsonValue mat_obj{JsonObject{}};
        mat_obj.setKey("id", mat->id.value);
        mat_obj.setKey("name", mat->name);
        mat_obj.setKey("base_color", encodeVec3(mat->base_color));
        mat_obj.setKey("metallic", static_cast<double>(mat->metallic));
        mat_obj.setKey("roughness", static_cast<double>(mat->roughness));
        mat_obj.setKey("ambient_occlusion", static_cast<double>(mat->ambient_occlusion));
        mat_obj.setKey("emissive_color", encodeVec3(mat->emissive_color));
        mat_obj.setKey("emissive_strength", static_cast<double>(mat->emissive_strength));
        mat_obj.setKey("opacity", static_cast<double>(mat->opacity));
        if (const auto it = document.preserved_fields.material_extra.find(mat->id);
            it != document.preserved_fields.material_extra.end()) {
            appendExtraFields(mat_obj, it->second);
        }
        materials_arr.push_back(std::move(mat_obj));
    }
    scene_json.setKey("materials", std::move(materials_arr));

    // 2. Sort and serialize meshes by MeshId.
    std::vector<const scene::MeshAsset*> sorted_meshes;
    sorted_meshes.reserve(document.scene.meshes().size());
    for (const auto& m : document.scene.meshes()) {
        sorted_meshes.push_back(&m);
    }
    std::sort(sorted_meshes.begin(), sorted_meshes.end(), [](const auto* a, const auto* b) {
        return a->id < b->id;
    });

    JsonArray meshes_arr;
    meshes_arr.reserve(sorted_meshes.size());
    for (const auto* mesh : sorted_meshes) {
        JsonValue mesh_obj{JsonObject{}};
        mesh_obj.setKey("id", mesh->id.value);
        mesh_obj.setKey("name", mesh->name);

        if (binary_builder != nullptr) {
            auto hash_res = binary_builder->addMesh(mesh->data);
            if (!hash_res) {
                return hash_res.error();
            }
            JsonValue chunk_ref{JsonObject{}};
            chunk_ref.setKey("uri", std::string(binary_bundle_uri));
            chunk_ref.setKey("content_hash", formatContentHashHex(hash_res.value()));
            mesh_obj.setKey("binary_chunk", std::move(chunk_ref));
        } else {
            JsonArray verts_arr;
            verts_arr.reserve(mesh->data.vertices.size());
            for (const auto& v : mesh->data.vertices) {
                JsonValue v_obj{JsonObject{}};
                v_obj.setKey("position", encodeVec3(v.position));
                v_obj.setKey("normal", encodeVec3(v.normal));
                v_obj.setKey("color", encodeVec3(v.color));
                v_obj.setKey("uv", encodeVec2(v.uv));
                verts_arr.push_back(std::move(v_obj));
            }
            mesh_obj.setKey("vertices", std::move(verts_arr));

            JsonArray idx_arr;
            idx_arr.reserve(mesh->data.indices.size());
            for (const std::uint32_t idx : mesh->data.indices) {
                idx_arr.emplace_back(static_cast<std::uint64_t>(idx));
            }
            mesh_obj.setKey("indices", std::move(idx_arr));
        }

        if (mesh->editable_mesh.has_value()) {
            mesh_obj.setKey("editable_mesh", encodeEditableMesh(mesh->editable_mesh.value()));
        }

        if (const auto it = document.preserved_fields.mesh_extra.find(mesh->id);
            it != document.preserved_fields.mesh_extra.end()) {
            appendExtraFields(mesh_obj, it->second);
        }

        meshes_arr.push_back(std::move(mesh_obj));
    }
    scene_json.setKey("meshes", std::move(meshes_arr));

    // 3. Sort and serialize objects by ObjectId.
    std::vector<const scene::SceneObject*> sorted_objects;
    sorted_objects.reserve(document.scene.objects().size());
    for (const auto& obj : document.scene.objects()) {
        sorted_objects.push_back(&obj);
    }
    std::sort(sorted_objects.begin(), sorted_objects.end(), [](const auto* a, const auto* b) {
        return a->id < b->id;
    });

    JsonArray objects_arr;
    objects_arr.reserve(sorted_objects.size());
    for (const auto* obj : sorted_objects) {
        JsonValue obj_json{JsonObject{}};
        obj_json.setKey("id", obj->id.value);
        obj_json.setKey("name", obj->name);
        obj_json.setKey("visible", obj->visible);
        obj_json.setKey("parent_id", obj->parent_id.value);

        JsonValue tf_json{JsonObject{}};
        tf_json.setKey("position", encodeVec3(obj->local_transform.position));
        tf_json.setKey("rotation", encodeQuat(obj->local_transform.rotation));
        tf_json.setKey("scale", encodeVec3(obj->local_transform.scale));
        obj_json.setKey("local_transform", std::move(tf_json));

        if (obj->mesh_id.has_value()) {
            obj_json.setKey("mesh_id", obj->mesh_id->value);
        }
        if (obj->material_id.has_value()) {
            obj_json.setKey("material_id", obj->material_id->value);
        }

        if (obj->camera.has_value()) {
            const auto& cam = obj->camera.value();
            JsonValue cam_json{JsonObject{}};
            cam_json.setKey(
                "projection",
                cam.projection == scene::ProjectionType::Perspective ? "perspective" : "orthographic");
            cam_json.setKey("fov_y_radians", static_cast<double>(cam.fov_y_radians));
            cam_json.setKey("orthographic_height", static_cast<double>(cam.orthographic_height));
            cam_json.setKey("near_plane", static_cast<double>(cam.near_plane));
            cam_json.setKey("far_plane", static_cast<double>(cam.far_plane));
            obj_json.setKey("camera", std::move(cam_json));
        }

        if (obj->directional_light.has_value()) {
            const auto& light = obj->directional_light.value();
            JsonValue light_json{JsonObject{}};
            light_json.setKey("color", encodeVec3(light.color));
            light_json.setKey("intensity", static_cast<double>(light.intensity));
            light_json.setKey("enabled", light.enabled);
            light_json.setKey("shadow", encodeShadowSettings(light.shadow));
            light_json.setKey("linking", encodeLightLinking(light.linking));
            obj_json.setKey("directional_light", std::move(light_json));
        }
        if (obj->point_light.has_value()) {
            const auto& light = obj->point_light.value();
            JsonValue light_json{JsonObject{}};
            light_json.setKey("color", encodeVec3(light.color));
            light_json.setKey("intensity", static_cast<double>(light.intensity));
            light_json.setKey("range", static_cast<double>(light.range));
            light_json.setKey("attenuation", static_cast<double>(light.attenuation));
            light_json.setKey("falloff", std::string(scene::lightFalloffModeSlug(light.falloff)));
            light_json.setKey("source_radius", static_cast<double>(light.source_radius));
            light_json.setKey("enabled", light.enabled);
            light_json.setKey("shadow", encodeShadowSettings(light.shadow));
            light_json.setKey("linking", encodeLightLinking(light.linking));
            obj_json.setKey("point_light", std::move(light_json));
        }
        if (obj->spot_light.has_value()) {
            const auto& light = obj->spot_light.value();
            JsonValue light_json{JsonObject{}};
            light_json.setKey("color", encodeVec3(light.color));
            light_json.setKey("intensity", static_cast<double>(light.intensity));
            light_json.setKey("range", static_cast<double>(light.range));
            light_json.setKey("attenuation", static_cast<double>(light.attenuation));
            light_json.setKey("falloff", std::string(scene::lightFalloffModeSlug(light.falloff)));
            light_json.setKey("inner_cone_radians", static_cast<double>(light.inner_cone_radians));
            light_json.setKey("outer_cone_radians", static_cast<double>(light.outer_cone_radians));
            light_json.setKey("cone_falloff", static_cast<double>(light.cone_falloff));
            light_json.setKey("enabled", light.enabled);
            light_json.setKey("shadow", encodeShadowSettings(light.shadow));
            light_json.setKey("linking", encodeLightLinking(light.linking));
            obj_json.setKey("spot_light", std::move(light_json));
        }
        if (obj->area_light.has_value()) {
            const auto& light = obj->area_light.value();
            JsonValue light_json{JsonObject{}};
            light_json.setKey("shape", std::string(scene::areaLightShapeSlug(light.shape)));
            light_json.setKey("color", encodeVec3(light.color));
            light_json.setKey("intensity", static_cast<double>(light.intensity));
            light_json.setKey("width", static_cast<double>(light.width));
            light_json.setKey("height", static_cast<double>(light.height));
            light_json.setKey("range", static_cast<double>(light.range));
            light_json.setKey("two_sided", light.two_sided);
            light_json.setKey("sample_quality", static_cast<std::uint64_t>(light.sample_quality));
            light_json.setKey("enabled", light.enabled);
            light_json.setKey("shadow", encodeShadowSettings(light.shadow));
            light_json.setKey("linking", encodeLightLinking(light.linking));
            obj_json.setKey("area_light", std::move(light_json));
        }

        if (obj->locked) {
            obj_json.setKey("locked", true);
        }
        if (obj->locked_channels_mask != 0u) {
            obj_json.setKey("locked_channels_mask", static_cast<std::uint64_t>(obj->locked_channels_mask));
        }
        if (!obj->pivot_offset.approxEqual(math::Vec3::zero(), 1.0e-6f)) {
            obj_json.setKey("pivot_offset", encodeVec3(obj->pivot_offset));
        }
        if (!obj->custom_attributes.empty()) {
            JsonArray ca_arr;
            ca_arr.reserve(obj->custom_attributes.size());
            for (const auto& ca : obj->custom_attributes) {
                JsonValue ca_json{JsonObject{}};
                ca_json.setKey("name", ca.name);
                ca_json.setKey("value", ca.value);
                ca_json.setKey("min_value", ca.min_value);
                ca_json.setKey("max_value", ca.max_value);
                ca_json.setKey("has_limits", ca.has_limits);
                ca_json.setKey("keyable", ca.keyable);
                ca_json.setKey("locked", ca.locked);
                ca_arr.push_back(std::move(ca_json));
            }
            obj_json.setKey("custom_attributes", std::move(ca_arr));
        }

        if (const auto it = document.preserved_fields.object_extra.find(obj->id);
            it != document.preserved_fields.object_extra.end()) {
            appendExtraFields(obj_json, it->second);
        }

        objects_arr.push_back(std::move(obj_json));
    }
    scene_json.setKey("objects", std::move(objects_arr));

    // 3b. Serialize Maya Display Layers (when non-empty).
    if (!document.scene.displayLayers().empty()) {
        JsonArray layers_arr;
        for (const auto& layer : document.scene.displayLayers()) {
            JsonValue lj{JsonObject{}};
            lj.setKey("id", static_cast<std::uint64_t>(layer.id));
            lj.setKey("name", layer.name);
            lj.setKey("visible", layer.visible);
            lj.setKey("playback_visible", layer.playback_visible);
            lj.setKey("display_type", std::string(scene::displayLayerTypeSlug(layer.display_type)));
            lj.setKey("color", encodeVec3(layer.color));
            JsonArray mem;
            for (const auto oid : layer.members) {
                mem.emplace_back(oid.value);
            }
            lj.setKey("members", std::move(mem));
            layers_arr.push_back(std::move(lj));
        }
        scene_json.setKey("display_layers", std::move(layers_arr));
    }

    // 3c. Serialize Maya Keyframe Timeline & Animation Tracks (when non-default or non-empty).
    {
        const auto& tl = document.scene.timeline();
        const scene::TimelineSettings def_tl{};
        const bool non_default_tl =
            std::fabs(tl.current_frame - def_tl.current_frame) > 1.0e-4f ||
            std::fabs(tl.start_frame - def_tl.start_frame) > 1.0e-4f ||
            std::fabs(tl.playback_start - def_tl.playback_start) > 1.0e-4f ||
            std::fabs(tl.playback_end - def_tl.playback_end) > 1.0e-4f ||
            std::fabs(tl.end_frame - def_tl.end_frame) > 1.0e-4f ||
            std::fabs(tl.fps - def_tl.fps) > 1.0e-4f ||
            tl.loop_mode != def_tl.loop_mode ||
            tl.auto_key != def_tl.auto_key;

        if (non_default_tl || !document.scene.animationTracks().empty()) {
            JsonValue anim_json{JsonObject{}};
            JsonValue tl_json{JsonObject{}};
            tl_json.setKey("current_frame", static_cast<double>(tl.current_frame));
            tl_json.setKey("start_frame", static_cast<double>(tl.start_frame));
            tl_json.setKey("playback_start", static_cast<double>(tl.playback_start));
            tl_json.setKey("playback_end", static_cast<double>(tl.playback_end));
            tl_json.setKey("end_frame", static_cast<double>(tl.end_frame));
            tl_json.setKey("fps", static_cast<double>(tl.fps));
            tl_json.setKey("loop_mode", std::string(scene::timelineLoopModeSlug(tl.loop_mode)));
            tl_json.setKey("auto_key", tl.auto_key);
            anim_json.setKey("timeline", std::move(tl_json));

            JsonArray tracks_arr;
            for (const auto& tr : document.scene.animationTracks()) {
                JsonValue tr_json{JsonObject{}};
                tr_json.setKey("object_id", tr.object_id.value);
                JsonArray keys_arr;
                for (const auto& kf : tr.keyframes) {
                    JsonValue kj{JsonObject{}};
                    kj.setKey("frame", static_cast<double>(kf.frame));
                    kj.setKey("position", encodeVec3(kf.position));
                    kj.setKey("rotation_deg", encodeVec3(kf.rotation_deg));
                    kj.setKey("scale", encodeVec3(kf.scale));
                    kj.setKey("visible", kf.visible);
                    keys_arr.push_back(std::move(kj));
                }
                tr_json.setKey("keyframes", std::move(keys_arr));
                tracks_arr.push_back(std::move(tr_json));
            }
            anim_json.setKey("tracks", std::move(tracks_arr));
            scene_json.setKey("animation", std::move(anim_json));
        }
    }

    // 3b. Serialize Scene Environment / HDRI & IBL settings (v1.3).
    {
        const auto& env = document.scene.environment();
        JsonValue env_json{JsonObject{}};
        env_json.setKey("enabled", env.enabled);
        env_json.setKey("intensity", static_cast<double>(env.intensity));
        env_json.setKey("rotation_radians", static_cast<double>(env.rotation_radians));
        env_json.setKey("diffuse_ibl_scale", static_cast<double>(env.diffuse_ibl_scale));
        env_json.setKey("specular_ibl_scale", static_cast<double>(env.specular_ibl_scale));
        env_json.setKey("fallback_zenith_color", encodeVec3(env.fallback_zenith_color));
        env_json.setKey("fallback_horizon_color", encodeVec3(env.fallback_horizon_color));
        env_json.setKey("source_path", env.source_path);
        if (env.hasHdri() && env.hdri_asset != nullptr) {
            env_json.setKey("asset_name", env.hdri_asset->name);
            const bool embed_portable =
                !env.hdri_asset->portable_hdr_bytes.empty() &&
                (!prefer_external_hdri_paths || env.source_path.empty());
            if (embed_portable) {
                env_json.setKey(
                    "embedded_hdr_base64",
                    encodeBase64(env.hdri_asset->portable_hdr_bytes));
            }
        }
        scene_json.setKey("environment", std::move(env_json));
    }

    appendExtraFields(scene_json, document.preserved_fields.scene_extra);
    root.setKey("scene", std::move(scene_json));

    // 4. Serialize Stage 4 editor_state & workspace layout.
    JsonValue ed_json{JsonObject{}};
    ed_json.setKey("edit_mode", std::string(editModeSlug(document.editor_state.edit_mode)));
    ed_json.setKey("gizmo_tool", document.editor_state.gizmo_tool);
    ed_json.setKey("gizmo_space", document.editor_state.gizmo_space);
    ed_json.setKey("selected_object_id", document.editor_state.selected_object_id.value);
    ed_json.setKey("active_material_id", document.editor_state.active_material_id.value);

    JsonValue sel_json{JsonObject{}};
    sel_json.setKey("vertices", encodeUint32Array(document.editor_state.mesh_selection.vertices));
    sel_json.setKey("edges", encodeUint32Array(document.editor_state.mesh_selection.edges));
    sel_json.setKey("faces", encodeUint32Array(document.editor_state.mesh_selection.faces));
    ed_json.setKey("mesh_selection", std::move(sel_json));
    appendExtraFields(ed_json, document.preserved_fields.editor_state_extra);
    root.setKey("editor_state", std::move(ed_json));

    root.setKey(
        "workspace",
        ProjectSerializer::encodeWorkspaceJson(document.workspace, document.preserved_fields.workspace_extra));

    appendExtraFields(root, document.preserved_fields.root_extra);
    return writeJson(root, pretty);
}

core::Result<ProjectDocument> deserializeDocumentImpl(
    std::string_view json_text,
    const std::filesystem::path& base_dir,
    const platform::IFileSystem* file_system) {
    auto parsed = parseJson(json_text);
    if (!parsed) {
        return parsed.error();
    }

    const JsonValue& root = parsed.value();
    if (!root.isObject()) {
        return core::Result<ProjectDocument>::fail(
            core::ErrorCode::ValidationError,
            "Project root JSON value must be an object");
    }

    const JsonValue* format_val = root.findKey("format");
    if (format_val == nullptr || !format_val->isString() ||
        format_val->asString() != ProjectSerializer::kFormatIdentifier) {
        return core::Result<ProjectDocument>::fail(
            core::ErrorCode::ValidationError,
            "Invalid or missing 'format' identifier; expected 'finaleffect.project'");
    }

    const JsonValue* ver_val = root.findKey("schema_version");
    if (ver_val == nullptr || !ver_val->isObject()) {
        return core::Result<ProjectDocument>::fail(
            core::ErrorCode::UnsupportedVersion,
            "Missing or invalid 'schema_version' object");
    }

    auto major_res = decodeUint64(ver_val->findKey("major"), "schema_version.major");
    auto minor_res = decodeUint64(ver_val->findKey("minor"), "schema_version.minor");
    if (!major_res) return major_res.error();
    if (!minor_res) return minor_res.error();

    if (major_res.value() != core::kProjectSchemaMajor || minor_res.value() > core::kProjectSchemaMinor) {
        return core::Result<ProjectDocument>::fail(
            core::ErrorCode::UnsupportedVersion,
            "Unsupported project schema version " + std::to_string(major_res.value()) + "." +
                std::to_string(minor_res.value()) + " (supported: " +
                std::to_string(core::kProjectSchemaMajor) + ".0.." +
                std::to_string(core::kProjectSchemaMinor) + ")");
    }

    const JsonValue* coord_val = root.findKey("coordinate_system");
    if (coord_val == nullptr || !coord_val->isString() ||
        coord_val->asString() != ProjectSerializer::kCoordinateSystem) {
        return core::Result<ProjectDocument>::fail(
            core::ErrorCode::ValidationError,
            "Unsupported or missing 'coordinate_system'; expected 'right-handed-y-up'");
    }

    ProjectDocument doc;
    captureUnknownFields(
        root,
        {"format", "schema_version", "coordinate_system", "metadata", "scene", "editor_state", "workspace"},
        "root",
        doc.preserved_fields.root_extra,
        &doc.load_warnings);

    if (const JsonValue* meta_val = root.findKey("metadata"); meta_val != nullptr) {
        if (!meta_val->isObject()) {
            return core::Result<ProjectDocument>::fail(
                core::ErrorCode::ValidationError,
                "'metadata' must be a JSON object");
        }
        if (const auto* pn = meta_val->findKey("project_name"); pn != nullptr) {
            if (!pn->isString() || pn->asString().empty()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'metadata.project_name' must be a non-empty string");
            }
            doc.metadata.project_name = pn->asString();
        }
        if (const auto* au = meta_val->findKey("author"); au != nullptr && au->isString()) {
            doc.metadata.author = au->asString();
        }
        if (const auto* ds = meta_val->findKey("description"); ds != nullptr && ds->isString()) {
            doc.metadata.description = ds->asString();
        }
        if (const auto* ev = meta_val->findKey("engine_version"); ev != nullptr && ev->isString()) {
            doc.metadata.engine_version = ev->asString();
        }
        captureUnknownFields(
            *meta_val,
            {"project_name", "author", "description", "engine_version"},
            "metadata",
            doc.preserved_fields.metadata_extra,
            &doc.load_warnings);
    }

    const JsonValue* scene_val = root.findKey("scene");
    if (scene_val == nullptr || !scene_val->isObject()) {
        return core::Result<ProjectDocument>::fail(
            core::ErrorCode::ValidationError,
            "Missing or invalid 'scene' object");
    }

    if (const auto* sn = scene_val->findKey("name"); sn != nullptr) {
        if (!sn->isString() || sn->asString().empty()) {
            return core::Result<ProjectDocument>::fail(
                core::ErrorCode::ValidationError,
                "'scene.name' must be a non-empty string");
        }
        doc.scene.setName(sn->asString());
    }
    captureUnknownFields(
        *scene_val,
        {"name", "active_camera_id", "materials", "meshes", "objects", "environment", "display_layers", "animation"},
        "scene",
        doc.preserved_fields.scene_extra,
        &doc.load_warnings);

    // 1. Load PBR materials FIRST so mesh face assignments and object assignments validate against them.
    if (const JsonValue* mats_val = scene_val->findKey("materials"); mats_val != nullptr && !mats_val->isNull()) {
        if (!mats_val->isArray()) {
            return core::Result<ProjectDocument>::fail(
                core::ErrorCode::ValidationError,
                "'scene.materials' must be an array");
        }
        for (const auto& mat_json : mats_val->asArray()) {
            if (!mat_json.isObject()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "Each entry in 'scene.materials' must be an object");
            }
            auto id_res = decodeUint64(mat_json.findKey("id"), "material.id");
            if (!id_res) return id_res.error();
            const scene::MaterialId mat_id{id_res.value()};

            const auto* m_name = mat_json.findKey("name");
            if (m_name == nullptr || !m_name->isString() || m_name->asString().empty()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "Material 'name' must be a non-empty string");
            }
            auto base_col = decodeVec3(mat_json.findKey("base_color"), "material.base_color");
            auto metallic = decodeFloat(mat_json.findKey("metallic"), "material.metallic");
            auto roughness = decodeFloat(mat_json.findKey("roughness"), "material.roughness");
            if (!base_col) return base_col.error();
            if (!metallic) return metallic.error();
            if (!roughness) return roughness.error();

            scene::PbrMaterial mat{
                .id = mat_id,
                .name = m_name->asString(),
                .base_color = base_col.value(),
                .metallic = metallic.value(),
                .roughness = roughness.value(),
            };
            if (const auto* ao_val = mat_json.findKey("ambient_occlusion"); ao_val != nullptr) {
                auto ao = decodeFloat(ao_val, "material.ambient_occlusion");
                if (!ao) return ao.error();
                mat.ambient_occlusion = ao.value();
            }
            if (const auto* ec_val = mat_json.findKey("emissive_color"); ec_val != nullptr) {
                auto ec = decodeVec3(ec_val, "material.emissive_color");
                if (!ec) return ec.error();
                mat.emissive_color = ec.value();
            }
            if (const auto* es_val = mat_json.findKey("emissive_strength"); es_val != nullptr) {
                auto es = decodeFloat(es_val, "material.emissive_strength");
                if (!es) return es.error();
                mat.emissive_strength = es.value();
            }
            if (const auto* op_val = mat_json.findKey("opacity"); op_val != nullptr) {
                auto op = decodeFloat(op_val, "material.opacity");
                if (!op) return op.error();
                mat.opacity = op.value();
            }

            auto create_st = doc.scene.createMaterialWithId(mat_id, std::move(mat));
            if (!create_st) {
                return create_st.error();
            }

            JsonObject mat_extra;
            captureUnknownFields(
                mat_json,
                {"id", "name", "base_color", "metallic", "roughness",
                 "ambient_occlusion", "emissive_color", "emissive_strength", "opacity"},
                "scene.materials[" + std::to_string(mat_id.value) + "]",
                mat_extra,
                &doc.load_warnings);
            if (!mat_extra.empty()) {
                doc.preserved_fields.material_extra.emplace(mat_id, std::move(mat_extra));
            }
        }
    }

    // Cache decoded .fe3dbin archives per companion filename during load.
    std::unordered_map<std::string, BinaryAssetArchive> archive_cache;

    // 2. Load and validate meshes (supporting both triangulated v1.0/v1.1 and editable_mesh v1.2).
    if (const JsonValue* meshes_val = scene_val->findKey("meshes"); meshes_val != nullptr) {
        if (!meshes_val->isArray()) {
            return core::Result<ProjectDocument>::fail(
                core::ErrorCode::ValidationError,
                "'scene.meshes' must be an array");
        }
        for (const auto& m_json : meshes_val->asArray()) {
            if (!m_json.isObject()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "Each entry in 'scene.meshes' must be an object");
            }
            auto id_res = decodeUint64(m_json.findKey("id"), "mesh.id");
            if (!id_res) return id_res.error();
            const scene::MeshId mesh_id{id_res.value()};

            const auto* m_name = m_json.findKey("name");
            if (m_name == nullptr || !m_name->isString() || m_name->asString().empty()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "Mesh 'name' must be a non-empty string");
            }

            // Always validate companion binary_chunk or inline triangulated data if present so corrupted archives fail cleanly!
            scene::MeshData mesh_data;
            bool has_tri_payload = false;
            if (const auto* chunk_val = m_json.findKey("binary_chunk");
                chunk_val != nullptr && !chunk_val->isNull()) {
                has_tri_payload = true;
                if (file_system == nullptr) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "Mesh references external 'binary_chunk' (.fe3dbin), which requires loadFromFile");
                }
                if (!chunk_val->isObject()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "'mesh.binary_chunk' must be an object");
                }
                const auto* uri_val = chunk_val->findKey("uri");
                const auto* hash_val = chunk_val->findKey("content_hash");
                if (uri_val == nullptr || !uri_val->isString() ||
                    hash_val == nullptr || !hash_val->isString()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "'mesh.binary_chunk' requires string 'uri' and 'content_hash'");
                }

                const std::string& uri = uri_val->asString();
                if (!isSafeCompanionFilename(uri)) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "Unsafe or non-local binary_chunk 'uri' rejected",
                        uri);
                }

                auto hash_res = parseContentHashHex(hash_val->asString());
                if (!hash_res) {
                    return hash_res.error();
                }

                auto cache_it = archive_cache.find(uri);
                if (cache_it == archive_cache.end()) {
                    const std::filesystem::path bin_path =
                        base_dir.empty() ? std::filesystem::path(uri) : (base_dir / uri);
                    auto archive_res = BinaryAssetArchive::loadFromFile(bin_path, *file_system);
                    if (!archive_res) {
                        return archive_res.error();
                    }
                    cache_it = archive_cache.emplace(uri, std::move(archive_res.value())).first;
                }

                auto extracted = cache_it->second.extractMesh(hash_res.value());
                if (!extracted) {
                    return extracted.error();
                }
                mesh_data = std::move(extracted.value());
            } else if (m_json.findKey("vertices") != nullptr || m_json.findKey("indices") != nullptr) {
                has_tri_payload = true;
                const auto* verts_val = m_json.findKey("vertices");
                const auto* idx_val = m_json.findKey("indices");
                if (verts_val == nullptr || !verts_val->isArray() || idx_val == nullptr || !idx_val->isArray()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "Mesh requires 'vertices' and 'indices' arrays (or 'binary_chunk')");
                }

                mesh_data.vertices.reserve(verts_val->asArray().size());
                for (const auto& v_json : verts_val->asArray()) {
                    if (!v_json.isObject()) {
                        return core::Result<ProjectDocument>::fail(
                            core::ErrorCode::ValidationError,
                            "Mesh vertex entry must be an object");
                    }
                    auto pos = decodeVec3(v_json.findKey("position"), "vertex.position");
                    auto nrm = decodeVec3(v_json.findKey("normal"), "vertex.normal");
                    auto col = decodeVec3(v_json.findKey("color"), "vertex.color");
                    auto uv = decodeVec2(v_json.findKey("uv"), "vertex.uv");
                    if (!pos) return pos.error();
                    if (!nrm) return nrm.error();
                    if (!col) return col.error();
                    if (!uv) return uv.error();
                    mesh_data.vertices.push_back(scene::Vertex{
                        .position = pos.value(),
                        .normal = nrm.value(),
                        .color = col.value(),
                        .uv = uv.value(),
                    });
                }

                mesh_data.indices.reserve(idx_val->asArray().size());
                for (const auto& idx_entry : idx_val->asArray()) {
                    auto i_res = decodeUint64(&idx_entry, "mesh.indices[]");
                    if (!i_res) return i_res.error();
                    if (i_res.value() > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
                        return core::Result<ProjectDocument>::fail(
                            core::ErrorCode::ValidationError,
                            "Mesh index exceeds uint32_t range");
                    }
                    mesh_data.indices.push_back(static_cast<std::uint32_t>(i_res.value()));
                }
            }

            if (const auto* em_val = m_json.findKey("editable_mesh"); em_val != nullptr && !em_val->isNull()) {
                auto em_res = decodeEditableMesh(*em_val);
                if (!em_res) {
                    return em_res.error();
                }
                auto reg_st = doc.scene.registerEditableMeshWithId(
                    mesh_id,
                    m_name->asString(),
                    std::move(em_res.value()));
                if (!reg_st) {
                    return reg_st.error();
                }
            } else {
                if (!has_tri_payload) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "Mesh requires 'vertices'+'indices', 'binary_chunk', or 'editable_mesh'");
                }
                auto reg_status = doc.scene.registerMeshWithId(
                    mesh_id,
                    m_name->asString(),
                    std::move(mesh_data));
                if (!reg_status) {
                    return reg_status.error();
                }
            }

            JsonObject mesh_extra;
            captureUnknownFields(
                m_json,
                {"id", "name", "vertices", "indices", "binary_chunk", "editable_mesh"},
                "scene.meshes[" + std::to_string(mesh_id.value) + "]",
                mesh_extra,
                &doc.load_warnings);
            if (!mesh_extra.empty()) {
                doc.preserved_fields.mesh_extra.emplace(mesh_id, std::move(mesh_extra));
            }
        }
    }

    // 3. Load objects in two passes so parent/child order in JSON is order-independent and cycle-checked.
    const JsonValue* objects_val = scene_val->findKey("objects");
    if (objects_val == nullptr || !objects_val->isArray()) {
        return core::Result<ProjectDocument>::fail(
            core::ErrorCode::ValidationError,
            "'scene.objects' must be an array");
    }

    struct PendingParentLink {
        scene::ObjectId child;
        scene::ObjectId parent;
    };
    std::vector<PendingParentLink> pending_links;
    pending_links.reserve(objects_val->asArray().size());

    for (const auto& obj_json : objects_val->asArray()) {
        if (!obj_json.isObject()) {
            return core::Result<ProjectDocument>::fail(
                core::ErrorCode::ValidationError,
                "Each entry in 'scene.objects' must be an object");
        }

        auto id_res = decodeUint64(obj_json.findKey("id"), "object.id");
        if (!id_res) return id_res.error();
        const scene::ObjectId obj_id{id_res.value()};

        const auto* name_val = obj_json.findKey("name");
        if (name_val == nullptr || !name_val->isString() || name_val->asString().empty()) {
            return core::Result<ProjectDocument>::fail(
                core::ErrorCode::ValidationError,
                "Scene object 'name' must be a non-empty string");
        }

        auto create_st = doc.scene.createObjectWithId(obj_id, name_val->asString());
        if (!create_st) {
            return create_st.error();
        }

        if (const auto* vis_val = obj_json.findKey("visible"); vis_val != nullptr) {
            if (!vis_val->isBool()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'object.visible' must be a boolean");
            }
            auto st = doc.scene.setObjectVisible(obj_id, vis_val->asBool());
            if (!st) return st.error();
        }

        if (const auto* parent_val = obj_json.findKey("parent_id"); parent_val != nullptr && !parent_val->isNull()) {
            auto p_res = decodeUint64(parent_val, "object.parent_id");
            if (!p_res) return p_res.error();
            if (p_res.value() != 0) {
                pending_links.push_back(PendingParentLink{obj_id, scene::ObjectId{p_res.value()}});
            }
        }

        const auto* tf_val = obj_json.findKey("local_transform");
        if (tf_val == nullptr || !tf_val->isObject()) {
            return core::Result<ProjectDocument>::fail(
                core::ErrorCode::ValidationError,
                "Scene object requires 'local_transform' object");
        }
        auto pos = decodeVec3(tf_val->findKey("position"), "local_transform.position");
        auto rot = decodeQuat(tf_val->findKey("rotation"), "local_transform.rotation");
        auto scl = decodeVec3(tf_val->findKey("scale"), "local_transform.scale");
        if (!pos) return pos.error();
        if (!rot) return rot.error();
        if (!scl) return scl.error();

        math::Transform tf{
            .position = pos.value(),
            .rotation = rot.value(),
            .scale = scl.value(),
        };
        auto tf_st = doc.scene.setObjectTransform(obj_id, tf);
        if (!tf_st) return tf_st.error();

        if (const auto* mesh_id_val = obj_json.findKey("mesh_id");
            mesh_id_val != nullptr && !mesh_id_val->isNull()) {
            auto m_res = decodeUint64(mesh_id_val, "object.mesh_id");
            if (!m_res) return m_res.error();
            if (m_res.value() == 0) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'object.mesh_id' cannot be 0");
            }
            auto m_st = doc.scene.assignMesh(obj_id, scene::MeshId{m_res.value()});
            if (!m_st) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    m_st.error().message,
                    m_st.error().context);
            }
        }

        if (const auto* mat_id_val = obj_json.findKey("material_id");
            mat_id_val != nullptr && !mat_id_val->isNull()) {
            auto mat_res = decodeUint64(mat_id_val, "object.material_id");
            if (!mat_res) return mat_res.error();
            if (mat_res.value() != 0) {
                auto mat_st = doc.scene.assignMaterial(obj_id, scene::MaterialId{mat_res.value()});
                if (!mat_st) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        mat_st.error().message,
                        mat_st.error().context);
                }
            }
        }

        if (const auto* cam_val = obj_json.findKey("camera"); cam_val != nullptr && !cam_val->isNull()) {
            if (!cam_val->isObject()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'object.camera' must be an object");
            }
            scene::CameraComponent cam{};
            const auto* proj_val = cam_val->findKey("projection");
            if (proj_val == nullptr || !proj_val->isString()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'camera.projection' must be 'perspective' or 'orthographic'");
            }
            if (proj_val->asString() == "perspective") {
                cam.projection = scene::ProjectionType::Perspective;
            } else if (proj_val->asString() == "orthographic") {
                cam.projection = scene::ProjectionType::Orthographic;
            } else {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "Unknown camera projection type: " + proj_val->asString());
            }

            auto fov = decodeFloat(cam_val->findKey("fov_y_radians"), "camera.fov_y_radians");
            auto oh = decodeFloat(cam_val->findKey("orthographic_height"), "camera.orthographic_height");
            auto np = decodeFloat(cam_val->findKey("near_plane"), "camera.near_plane");
            auto fp = decodeFloat(cam_val->findKey("far_plane"), "camera.far_plane");
            if (!fov) return fov.error();
            if (!oh) return oh.error();
            if (!np) return np.error();
            if (!fp) return fp.error();

            cam.fov_y_radians = fov.value();
            cam.orthographic_height = oh.value();
            cam.near_plane = np.value();
            cam.far_plane = fp.value();

            auto c_st = doc.scene.assignCamera(obj_id, cam);
            if (!c_st) return c_st.error();
        }

        if (const auto* light_val = obj_json.findKey("directional_light");
            light_val != nullptr && !light_val->isNull()) {
            if (!light_val->isObject()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'object.directional_light' must be an object");
            }
            auto col = decodeVec3(light_val->findKey("color"), "directional_light.color");
            auto inten = decodeFloat(light_val->findKey("intensity"), "directional_light.intensity");
            if (!col) return col.error();
            if (!inten) return inten.error();

            scene::DirectionalLightComponent light{
                .color = col.value(),
                .intensity = inten.value(),
            };
            if (const auto* en = light_val->findKey("enabled"); en != nullptr) {
                if (!en->isBool()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "'directional_light.enabled' must be a boolean");
                }
                light.enabled = en->asBool();
            }
            if (auto st = decodeShadowSettings(light_val->findKey("shadow"), light.shadow, "directional_light"); !st) {
                return st.error();
            }
            if (auto st = decodeLightLinking(light_val->findKey("linking"), light.linking, "directional_light"); !st) {
                return st.error();
            }
            auto l_st = doc.scene.assignDirectionalLight(obj_id, light);
            if (!l_st) return l_st.error();
        }

        if (const auto* light_val = obj_json.findKey("point_light");
            light_val != nullptr && !light_val->isNull()) {
            if (!light_val->isObject()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'object.point_light' must be an object");
            }
            auto col = decodeVec3(light_val->findKey("color"), "point_light.color");
            auto inten = decodeFloat(light_val->findKey("intensity"), "point_light.intensity");
            if (!col) return col.error();
            if (!inten) return inten.error();

            scene::PointLightComponent light{
                .color = col.value(),
                .intensity = inten.value(),
            };
            if (const auto* rg = light_val->findKey("range"); rg != nullptr) {
                auto v = decodeFloat(rg, "point_light.range");
                if (!v) return v.error();
                light.range = v.value();
            }
            if (const auto* at = light_val->findKey("attenuation"); at != nullptr) {
                auto v = decodeFloat(at, "point_light.attenuation");
                if (!v) return v.error();
                light.attenuation = v.value();
            } else if (const auto* fe = light_val->findKey("falloff_exponent"); fe != nullptr) {
                auto v = decodeFloat(fe, "point_light.falloff_exponent");
                if (!v) return v.error();
                light.attenuation = v.value();
            }
            if (const auto* fo = light_val->findKey("falloff"); fo != nullptr) {
                if (!fo->isString()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "'point_light.falloff' must be a string");
                }
                const auto parsed_fo = scene::parseLightFalloffModeSlug(fo->asString());
                if (!parsed_fo.has_value()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "Unknown point_light falloff: " + fo->asString());
                }
                light.falloff = parsed_fo.value();
            }
            if (const auto* sr = light_val->findKey("source_radius"); sr != nullptr) {
                auto v = decodeFloat(sr, "point_light.source_radius");
                if (!v) return v.error();
                light.source_radius = v.value();
            }
            if (const auto* en = light_val->findKey("enabled"); en != nullptr) {
                if (!en->isBool()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "'point_light.enabled' must be a boolean");
                }
                light.enabled = en->asBool();
            }
            if (auto st = decodeShadowSettings(light_val->findKey("shadow"), light.shadow, "point_light"); !st) {
                return st.error();
            }
            if (auto st = decodeLightLinking(light_val->findKey("linking"), light.linking, "point_light"); !st) {
                return st.error();
            }
            auto l_st = doc.scene.assignPointLight(obj_id, light);
            if (!l_st) return l_st.error();
        }

        if (const auto* light_val = obj_json.findKey("spot_light");
            light_val != nullptr && !light_val->isNull()) {
            if (!light_val->isObject()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'object.spot_light' must be an object");
            }
            auto col = decodeVec3(light_val->findKey("color"), "spot_light.color");
            auto inten = decodeFloat(light_val->findKey("intensity"), "spot_light.intensity");
            if (!col) return col.error();
            if (!inten) return inten.error();

            scene::SpotLightComponent light{
                .color = col.value(),
                .intensity = inten.value(),
            };
            if (const auto* rg = light_val->findKey("range"); rg != nullptr) {
                auto v = decodeFloat(rg, "spot_light.range");
                if (!v) return v.error();
                light.range = v.value();
            }
            if (const auto* at = light_val->findKey("attenuation"); at != nullptr) {
                auto v = decodeFloat(at, "spot_light.attenuation");
                if (!v) return v.error();
                light.attenuation = v.value();
            } else if (const auto* fe = light_val->findKey("falloff_exponent"); fe != nullptr) {
                auto v = decodeFloat(fe, "spot_light.falloff_exponent");
                if (!v) return v.error();
                light.attenuation = v.value();
            }
            if (const auto* fo = light_val->findKey("falloff"); fo != nullptr) {
                if (!fo->isString()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "'spot_light.falloff' must be a string");
                }
                const auto parsed_fo = scene::parseLightFalloffModeSlug(fo->asString());
                if (!parsed_fo.has_value()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "Unknown spot_light falloff: " + fo->asString());
                }
                light.falloff = parsed_fo.value();
            }
            if (const auto* ic = light_val->findKey("inner_cone_radians"); ic != nullptr) {
                auto v = decodeFloat(ic, "spot_light.inner_cone_radians");
                if (!v) return v.error();
                light.inner_cone_radians = v.value();
            }
            if (const auto* oc = light_val->findKey("outer_cone_radians"); oc != nullptr) {
                auto v = decodeFloat(oc, "spot_light.outer_cone_radians");
                if (!v) return v.error();
                light.outer_cone_radians = v.value();
            }
            if (const auto* cf = light_val->findKey("cone_falloff"); cf != nullptr) {
                auto v = decodeFloat(cf, "spot_light.cone_falloff");
                if (!v) return v.error();
                light.cone_falloff = v.value();
            }
            if (const auto* en = light_val->findKey("enabled"); en != nullptr) {
                if (!en->isBool()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "'spot_light.enabled' must be a boolean");
                }
                light.enabled = en->asBool();
            }
            if (auto st = decodeShadowSettings(light_val->findKey("shadow"), light.shadow, "spot_light"); !st) {
                return st.error();
            }
            if (auto st = decodeLightLinking(light_val->findKey("linking"), light.linking, "spot_light"); !st) {
                return st.error();
            }
            auto l_st = doc.scene.assignSpotLight(obj_id, light);
            if (!l_st) return l_st.error();
        }

        if (const auto* light_val = obj_json.findKey("area_light");
            light_val != nullptr && !light_val->isNull()) {
            if (!light_val->isObject()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'object.area_light' must be an object");
            }
            auto col = decodeVec3(light_val->findKey("color"), "area_light.color");
            auto inten = decodeFloat(light_val->findKey("intensity"), "area_light.intensity");
            if (!col) return col.error();
            if (!inten) return inten.error();

            scene::AreaLightComponent light{
                .color = col.value(),
                .intensity = inten.value(),
            };
            if (const auto* sh = light_val->findKey("shape"); sh != nullptr) {
                if (!sh->isString()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "'area_light.shape' must be a string");
                }
                const auto parsed_sh = scene::parseAreaLightShapeSlug(sh->asString());
                if (!parsed_sh.has_value()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "Unknown area_light shape: " + sh->asString());
                }
                light.shape = parsed_sh.value();
            }
            if (const auto* wd = light_val->findKey("width"); wd != nullptr) {
                auto v = decodeFloat(wd, "area_light.width");
                if (!v) return v.error();
                light.width = v.value();
            }
            if (const auto* ht = light_val->findKey("height"); ht != nullptr) {
                auto v = decodeFloat(ht, "area_light.height");
                if (!v) return v.error();
                light.height = v.value();
            }
            if (const auto* rg = light_val->findKey("range"); rg != nullptr) {
                auto v = decodeFloat(rg, "area_light.range");
                if (!v) return v.error();
                light.range = v.value();
            }
            if (const auto* ts = light_val->findKey("two_sided"); ts != nullptr) {
                if (!ts->isBool()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "'area_light.two_sided' must be a boolean");
                }
                light.two_sided = ts->asBool();
            }
            if (const auto* sq = light_val->findKey("sample_quality"); sq != nullptr) {
                auto v = decodeUint64(sq, "area_light.sample_quality");
                if (!v) return v.error();
                light.sample_quality = static_cast<std::uint32_t>(std::clamp<std::uint64_t>(v.value(), 1u, 3u));
            }
            if (const auto* en = light_val->findKey("enabled"); en != nullptr) {
                if (!en->isBool()) {
                    return core::Result<ProjectDocument>::fail(
                        core::ErrorCode::ValidationError,
                        "'area_light.enabled' must be a boolean");
                }
                light.enabled = en->asBool();
            }
            if (auto st = decodeShadowSettings(light_val->findKey("shadow"), light.shadow, "area_light"); !st) {
                return st.error();
            }
            if (auto st = decodeLightLinking(light_val->findKey("linking"), light.linking, "area_light"); !st) {
                return st.error();
            }
            auto l_st = doc.scene.assignAreaLight(obj_id, light);
            if (!l_st) return l_st.error();
        }

        if (const auto* lk = obj_json.findKey("locked"); lk != nullptr && lk->isBool()) {
            (void)doc.scene.setObjectLocked(obj_id, lk->asBool());
        }
        if (const auto* lcm = obj_json.findKey("locked_channels_mask"); lcm != nullptr && lcm->isNumber()) {
            auto mv = decodeUint64(lcm, "object.locked_channels_mask");
            if (!mv) return mv.error();
            (void)doc.scene.setObjectChannelLocks(obj_id, static_cast<std::uint16_t>(mv.value() & 0xFFFFu));
        }
        if (const auto* po = obj_json.findKey("pivot_offset"); po != nullptr && !po->isNull()) {
            auto pv = decodeVec3(po, "object.pivot_offset");
            if (!pv) return pv.error();
            (void)doc.scene.setObjectPivotOffset(obj_id, pv.value());
        }
        if (const auto* ca_val = obj_json.findKey("custom_attributes"); ca_val != nullptr && ca_val->isArray()) {
            std::vector<scene::CustomAttribute> attrs;
            for (const auto& entry : ca_val->asArray()) {
                if (!entry.isObject()) continue;
                const auto* nm = entry.findKey("name");
                const auto* vl = entry.findKey("value");
                if (nm == nullptr || !nm->isString() || nm->asString().empty() || vl == nullptr || !vl->isNumber()) {
                    continue;
                }
                scene::CustomAttribute attr;
                attr.name = nm->asString();
                attr.value = vl->asNumber();
                if (const auto* mn = entry.findKey("min_value"); mn != nullptr && mn->isNumber()) attr.min_value = mn->asNumber();
                if (const auto* mx = entry.findKey("max_value"); mx != nullptr && mx->isNumber()) attr.max_value = mx->asNumber();
                if (const auto* hl = entry.findKey("has_limits"); hl != nullptr && hl->isBool()) attr.has_limits = hl->asBool();
                if (const auto* ky = entry.findKey("keyable"); ky != nullptr && ky->isBool()) attr.keyable = ky->asBool();
                if (const auto* al = entry.findKey("locked"); al != nullptr && al->isBool()) attr.locked = al->asBool();
                attrs.push_back(std::move(attr));
            }
            (void)doc.scene.setObjectCustomAttributes(obj_id, std::move(attrs));
        }

        JsonObject obj_extra;
        captureUnknownFields(
            obj_json,
            {"id", "name", "visible", "parent_id", "local_transform",
             "mesh_id", "material_id", "camera",
             "directional_light", "point_light", "spot_light", "area_light",
             "locked", "locked_channels_mask", "pivot_offset", "custom_attributes"},
            "scene.objects[" + std::to_string(obj_id.value) + "]",
            obj_extra,
            &doc.load_warnings);
        if (!obj_extra.empty()) {
            doc.preserved_fields.object_extra.emplace(obj_id, std::move(obj_extra));
        }
    }

    // Sanitize Light Linking target lists so references to deleted/missing ObjectIds never dangle.
    {
        std::vector<scene::ObjectId> light_ids;
        for (const auto& obj : doc.scene.objects()) {
            if (obj.hasAnyLight()) {
                light_ids.push_back(obj.id);
            }
        }
        for (const auto lid : light_ids) {
            const auto* obj = doc.scene.findObject(lid);
            if (obj == nullptr) continue;
            const auto* link = obj->lightLinking();
            if (link == nullptr || link->linked_objects.empty()) continue;

            scene::LightLinkingSettings cleaned = *link;
            cleaned.linked_objects.clear();
            for (const auto target_id : link->linked_objects) {
                if (doc.scene.findObject(target_id) != nullptr) {
                    cleaned.linked_objects.push_back(target_id);
                } else {
                    doc.load_warnings.push_back(
                        "Pruned missing light-linking target id=" + std::to_string(target_id.value) +
                        " on light '" + obj->name + "'");
                }
            }
            cleaned.normalize();
            if (cleaned.linked_objects.size() != link->linked_objects.size()) {
                scene::AnyLightComponent updated = obj->anyLightComponent();
                if (auto* d = std::get_if<scene::DirectionalLightComponent>(&updated)) d->linking = std::move(cleaned);
                else if (auto* p = std::get_if<scene::PointLightComponent>(&updated)) p->linking = std::move(cleaned);
                else if (auto* s = std::get_if<scene::SpotLightComponent>(&updated)) s->linking = std::move(cleaned);
                else if (auto* a = std::get_if<scene::AreaLightComponent>(&updated)) a->linking = std::move(cleaned);
                (void)doc.scene.assignAnyLight(lid, updated);
            }
        }
    }

    // Decode optional Maya Display Layers.
    if (const auto* dl_val = scene_val->findKey("display_layers"); dl_val != nullptr && dl_val->isArray()) {
        std::vector<scene::DisplayLayer> layers;
        for (const auto& lj : dl_val->asArray()) {
            if (!lj.isObject()) continue;
            scene::DisplayLayer layer{};
            if (const auto* lid = lj.findKey("id"); lid != nullptr && lid->isNumber()) {
                auto v = decodeUint64(lid, "display_layers.id");
                if (v) layer.id = static_cast<std::uint32_t>(v.value());
            }
            if (const auto* lnm = lj.findKey("name"); lnm != nullptr && lnm->isString() && !lnm->asString().empty()) {
                layer.name = lnm->asString();
            }
            if (const auto* lv = lj.findKey("visible"); lv != nullptr && lv->isBool()) layer.visible = lv->asBool();
            if (const auto* lp = lj.findKey("playback_visible"); lp != nullptr && lp->isBool()) layer.playback_visible = lp->asBool();
            if (const auto* dt = lj.findKey("display_type"); dt != nullptr && dt->isString()) {
                if (auto parsed_dt = scene::parseDisplayLayerTypeSlug(dt->asString())) {
                    layer.display_type = *parsed_dt;
                }
            }
            if (const auto* lc = lj.findKey("color"); lc != nullptr) {
                if (auto cv = decodeVec3(lc, "display_layers.color")) layer.color = cv.value();
            }
            if (const auto* mem = lj.findKey("members"); mem != nullptr && mem->isArray()) {
                for (const auto& mv : mem->asArray()) {
                    if (auto oid = decodeUint64(&mv, "display_layers.members")) {
                        layer.members.push_back(scene::ObjectId{oid.value()});
                    }
                }
            }
            layers.push_back(std::move(layer));
        }
        (void)doc.scene.setDisplayLayers(std::move(layers));
    }

    // Decode optional Maya Keyframe Timeline & Animation Tracks.
    if (const auto* anim_val = scene_val->findKey("animation"); anim_val != nullptr && anim_val->isObject()) {
        if (const auto* tl_val = anim_val->findKey("timeline"); tl_val != nullptr && tl_val->isObject()) {
            scene::TimelineSettings tl = doc.scene.timeline();
            if (auto v = decodeFloat(tl_val->findKey("current_frame"), "timeline.current_frame")) tl.current_frame = v.value();
            if (auto v = decodeFloat(tl_val->findKey("start_frame"), "timeline.start_frame")) tl.start_frame = v.value();
            if (auto v = decodeFloat(tl_val->findKey("playback_start"), "timeline.playback_start")) tl.playback_start = v.value();
            if (auto v = decodeFloat(tl_val->findKey("playback_end"), "timeline.playback_end")) tl.playback_end = v.value();
            if (auto v = decodeFloat(tl_val->findKey("end_frame"), "timeline.end_frame")) tl.end_frame = v.value();
            if (auto v = decodeFloat(tl_val->findKey("fps"), "timeline.fps")) tl.fps = v.value();
            if (const auto* lm = tl_val->findKey("loop_mode"); lm != nullptr && lm->isString()) {
                if (auto parsed_lm = scene::parseTimelineLoopModeSlug(lm->asString())) tl.loop_mode = *parsed_lm;
            }
            if (const auto* ak = tl_val->findKey("auto_key"); ak != nullptr && ak->isBool()) tl.auto_key = ak->asBool();
            doc.scene.setTimeline(tl);
        }
        if (const auto* tr_val = anim_val->findKey("tracks"); tr_val != nullptr && tr_val->isArray()) {
            std::vector<scene::ObjectAnimationTrack> tracks;
            for (const auto& tj : tr_val->asArray()) {
                if (!tj.isObject()) continue;
                auto oid = decodeUint64(tj.findKey("object_id"), "animation.tracks.object_id");
                if (!oid) continue;
                scene::ObjectAnimationTrack tr{.object_id = scene::ObjectId{oid.value()}};
                if (const auto* kfs = tj.findKey("keyframes"); kfs != nullptr && kfs->isArray()) {
                    for (const auto& kj : kfs->asArray()) {
                        if (!kj.isObject()) continue;
                        scene::TransformKeyframe kf{};
                        if (auto v = decodeFloat(kj.findKey("frame"), "keyframe.frame")) kf.frame = v.value();
                        if (auto v = decodeVec3(kj.findKey("position"), "keyframe.position")) kf.position = v.value();
                        if (auto v = decodeVec3(kj.findKey("rotation_deg"), "keyframe.rotation_deg")) kf.rotation_deg = v.value();
                        if (auto v = decodeVec3(kj.findKey("scale"), "keyframe.scale")) kf.scale = v.value();
                        if (const auto* vis = kj.findKey("visible"); vis != nullptr && vis->isBool()) kf.visible = vis->asBool();
                        tr.keyframes.push_back(kf);
                    }
                }
                tracks.push_back(std::move(tr));
            }
            (void)doc.scene.setAnimationTracks(std::move(tracks));
        }
    }

    // Decode optional Stage 5.4 scene.environment (HDRI & Image-Based Lighting).
    if (const auto* env_val = scene_val->findKey("environment"); env_val != nullptr && !env_val->isNull()) {
        if (!env_val->isObject()) {
            return core::Result<ProjectDocument>::fail(
                core::ErrorCode::ValidationError,
                "'scene.environment' must be an object");
        }
        scene::EnvironmentLighting env = doc.scene.environment();
        if (const auto* en = env_val->findKey("enabled"); en != nullptr) {
            if (!en->isBool()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'scene.environment.enabled' must be a boolean");
            }
            env.enabled = en->asBool();
        }
        if (const auto* inten = env_val->findKey("intensity"); inten != nullptr) {
            auto v = decodeFloat(inten, "scene.environment.intensity");
            if (!v) return v.error();
            env.intensity = v.value();
        }
        if (const auto* rot = env_val->findKey("rotation_radians"); rot != nullptr) {
            auto v = decodeFloat(rot, "scene.environment.rotation_radians");
            if (!v) return v.error();
            env.rotation_radians = v.value();
        }
        if (const auto* diff = env_val->findKey("diffuse_ibl_scale"); diff != nullptr) {
            auto v = decodeFloat(diff, "scene.environment.diffuse_ibl_scale");
            if (!v) return v.error();
            env.diffuse_ibl_scale = v.value();
        }
        if (const auto* spec = env_val->findKey("specular_ibl_scale"); spec != nullptr) {
            auto v = decodeFloat(spec, "scene.environment.specular_ibl_scale");
            if (!v) return v.error();
            env.specular_ibl_scale = v.value();
        }
        if (const auto* zen = env_val->findKey("fallback_zenith_color"); zen != nullptr) {
            auto v = decodeVec3(zen, "scene.environment.fallback_zenith_color");
            if (!v) return v.error();
            env.fallback_zenith_color = v.value();
        }
        if (const auto* hor = env_val->findKey("fallback_horizon_color"); hor != nullptr) {
            auto v = decodeVec3(hor, "scene.environment.fallback_horizon_color");
            if (!v) return v.error();
            env.fallback_horizon_color = v.value();
        }
        std::string asset_name = "Environment.hdr";
        if (const auto* an = env_val->findKey("asset_name"); an != nullptr && an->isString() && !an->asString().empty()) {
            asset_name = an->asString();
        }
        if (const auto* sp = env_val->findKey("source_path"); sp != nullptr) {
            if (!sp->isString()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'scene.environment.source_path' must be a string");
            }
            env.source_path = sp->asString();
        }

        const auto* embedded_b64 = env_val->findKey("embedded_hdr_base64");
        if (!env.source_path.empty() && file_system != nullptr) {
            const std::filesystem::path raw_p(env.source_path);
            const std::filesystem::path resolved =
                (raw_p.is_absolute() || base_dir.empty()) ? raw_p : (base_dir / raw_p);
            auto hdri_res = scene::HdriEnvironmentAsset::loadFromFile(resolved, *file_system);
            if (hdri_res.hasValue()) {
                env.hdri_asset = std::move(hdri_res.value());
            } else {
                doc.load_warnings.push_back(
                    "External HDRI environment '" + env.source_path + "' could not be loaded (" +
                    hdri_res.error().message + "); falling back to studio sky environment.");
                env.hdri_asset = nullptr;
            }
        } else if (embedded_b64 != nullptr && embedded_b64->isString() && !embedded_b64->asString().empty()) {
            auto bytes_res = decodeBase64(embedded_b64->asString());
            if (!bytes_res) {
                doc.load_warnings.push_back(
                    "Embedded HDRI Base64 payload invalid (" + bytes_res.error().message +
                    "); falling back to studio sky environment.");
                env.hdri_asset = nullptr;
            } else {
                auto hdri_res = scene::HdriEnvironmentAsset::loadFromMemory(bytes_res.value(), asset_name);
                if (hdri_res.hasValue()) {
                    env.hdri_asset = std::move(hdri_res.value());
                } else {
                    doc.load_warnings.push_back(
                        "Embedded HDRI environment '" + asset_name + "' invalid (" +
                        hdri_res.error().message + "); falling back to studio sky environment.");
                    env.hdri_asset = nullptr;
                }
            }
        } else if (!env.source_path.empty()) {
            doc.load_warnings.push_back(
                "External HDRI environment '" + env.source_path +
                "' unavailable without filesystem context; falling back to studio sky environment.");
            env.hdri_asset = nullptr;
        }

        auto env_st = doc.scene.setEnvironment(std::move(env));
        if (!env_st) {
            return env_st.error();
        }
    }

    for (const auto& link : pending_links) {
        auto link_st = doc.scene.setParent(link.child, link.parent);
        if (!link_st) {
            return core::Result<ProjectDocument>::fail(
                link_st.error().code == core::ErrorCode::HierarchyCycle
                    ? core::ErrorCode::HierarchyCycle
                    : core::ErrorCode::ValidationError,
                link_st.error().message,
                "child=" + std::to_string(link.child.value) + ", parent=" + std::to_string(link.parent.value));
        }
    }

    if (const auto* active_cam_val = scene_val->findKey("active_camera_id");
        active_cam_val != nullptr && !active_cam_val->isNull()) {
        auto cam_id_res = decodeUint64(active_cam_val, "scene.active_camera_id");
        if (!cam_id_res) return cam_id_res.error();
        if (cam_id_res.value() != 0) {
            auto cam_st = doc.scene.setActiveCamera(scene::ObjectId{cam_id_res.value()});
            if (!cam_st) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    cam_st.error().message);
            }
        }
    }

    // 4. Decode optional Stage 4 editor_state.
    if (const JsonValue* ed_val = root.findKey("editor_state"); ed_val != nullptr && !ed_val->isNull()) {
        if (!ed_val->isObject()) {
            return core::Result<ProjectDocument>::fail(
                core::ErrorCode::ValidationError,
                "'editor_state' must be an object");
        }
        if (const auto* em_s = ed_val->findKey("edit_mode"); em_s != nullptr) {
            if (!em_s->isString()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'editor_state.edit_mode' must be a string");
            }
            auto em_res = parseEditModeSlug(em_s->asString());
            if (!em_res) return em_res.error();
            doc.editor_state.edit_mode = em_res.value();
        }
        if (const auto* gt = ed_val->findKey("gizmo_tool"); gt != nullptr) {
            if (!gt->isString() ||
                (gt->asString() != "translate" && gt->asString() != "rotate" && gt->asString() != "scale")) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'editor_state.gizmo_tool' must be 'translate', 'rotate', or 'scale'");
            }
            doc.editor_state.gizmo_tool = gt->asString();
        }
        if (const auto* gs = ed_val->findKey("gizmo_space"); gs != nullptr) {
            if (!gs->isString() || (gs->asString() != "world" && gs->asString() != "local")) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'editor_state.gizmo_space' must be 'world' or 'local'");
            }
            doc.editor_state.gizmo_space = gs->asString();
        }
        if (const auto* so = ed_val->findKey("selected_object_id"); so != nullptr && !so->isNull()) {
            auto so_res = decodeUint64(so, "editor_state.selected_object_id");
            if (!so_res) return so_res.error();
            const scene::ObjectId cand{so_res.value()};
            if (!cand.isValid() || doc.scene.findObject(cand) != nullptr) {
                doc.editor_state.selected_object_id = cand;
            }
        }
        if (const auto* am = ed_val->findKey("active_material_id"); am != nullptr && !am->isNull()) {
            auto am_res = decodeUint64(am, "editor_state.active_material_id");
            if (!am_res) return am_res.error();
            const scene::MaterialId cand{am_res.value()};
            if (!cand.isValid() || doc.scene.findMaterial(cand) != nullptr) {
                doc.editor_state.active_material_id = cand;
            }
        }
        if (const auto* ms = ed_val->findKey("mesh_selection"); ms != nullptr && !ms->isNull()) {
            if (!ms->isObject()) {
                return core::Result<ProjectDocument>::fail(
                    core::ErrorCode::ValidationError,
                    "'editor_state.mesh_selection' must be an object");
            }
            if (const auto* sv = ms->findKey("vertices"); sv != nullptr) {
                auto v_res = decodeUint32Array(sv, "mesh_selection.vertices");
                if (!v_res) return v_res.error();
                doc.editor_state.mesh_selection.vertices = std::move(v_res.value());
            }
            if (const auto* se = ms->findKey("edges"); se != nullptr) {
                auto e_res = decodeUint32Array(se, "mesh_selection.edges");
                if (!e_res) return e_res.error();
                doc.editor_state.mesh_selection.edges = std::move(e_res.value());
            }
            if (const auto* sf = ms->findKey("faces"); sf != nullptr) {
                auto f_res = decodeUint32Array(sf, "mesh_selection.faces");
                if (!f_res) return f_res.error();
                doc.editor_state.mesh_selection.faces = std::move(f_res.value());
            }

            // Sanitize element selection against selected object's EditableMesh counts if present.
            if (const auto* sel_obj = doc.scene.findObject(doc.editor_state.selected_object_id);
                sel_obj != nullptr && sel_obj->mesh_id.has_value()) {
                if (const auto* ma = doc.scene.findMesh(sel_obj->mesh_id.value());
                    ma != nullptr && ma->editable_mesh.has_value()) {
                    doc.editor_state.mesh_selection.sanitizeForCounts(
                        ma->editable_mesh->vertexCount(),
                        ma->editable_mesh->edgeCount(),
                        ma->editable_mesh->faceCount());
                }
            }
        }
        captureUnknownFields(
            *ed_val,
            {"edit_mode", "gizmo_tool", "gizmo_space", "selected_object_id", "active_material_id", "mesh_selection"},
            "editor_state",
            doc.preserved_fields.editor_state_extra,
            &doc.load_warnings);
    }

    // 5. Decode optional Stage 4 workspace state.
    if (const JsonValue* ws_val = root.findKey("workspace"); ws_val != nullptr && !ws_val->isNull()) {
        auto ws_res = ProjectSerializer::decodeWorkspaceJson(
            *ws_val,
            &doc.preserved_fields.workspace_extra,
            &doc.load_warnings);
        if (!ws_res) {
            return ws_res.error();
        }
        doc.workspace = std::move(ws_res.value());
    }

    return core::Result<ProjectDocument>::ok(std::move(doc));
}

} // namespace

JsonValue ProjectSerializer::encodeWorkspaceJson(
    const WorkspaceState& state,
    const JsonObject& extra_fields) {
    JsonValue ws{JsonObject{}};
    ws.setKey("layout_name", state.layout_name);
    ws.setKey("focused_panel", std::string(workspacePanelSlug(state.focused_panel)));
    ws.setKey("left_dock_width_ratio", static_cast<double>(state.left_dock_width_ratio));
    ws.setKey("right_dock_width_ratio", static_cast<double>(state.right_dock_width_ratio));
    ws.setKey("bottom_dock_height_ratio", static_cast<double>(state.bottom_dock_height_ratio));

    JsonArray panels_arr;
    panels_arr.reserve(state.panels.size());
    for (const auto& p : state.panels) {
        JsonValue p_obj{JsonObject{}};
        p_obj.setKey("id", std::string(workspacePanelSlug(p.id)));
        p_obj.setKey("visible", p.visible);
        p_obj.setKey("dock_region", std::string(dockRegionSlug(p.dock_region)));
        p_obj.setKey("tab_order", static_cast<std::uint64_t>(p.tab_order));
        panels_arr.push_back(std::move(p_obj));
    }
    ws.setKey("panels", std::move(panels_arr));
    if (state.area_layout) ws.setKey("area_layout", state.area_layout->toJson());
    appendExtraFields(ws, extra_fields);
    return ws;
}

core::Result<WorkspaceState> ProjectSerializer::decodeWorkspaceJson(
    const JsonValue& json,
    JsonObject* out_extra_fields,
    std::vector<std::string>* out_warnings) {
    if (!json.isObject()) {
        return core::Result<WorkspaceState>::fail(
            core::ErrorCode::ValidationError,
            "'workspace' must be a JSON object");
    }

    WorkspaceState ws{};
    if (const auto* ln = json.findKey("layout_name"); ln != nullptr) {
        if (!ln->isString() || ln->asString().empty()) {
            return core::Result<WorkspaceState>::fail(
                core::ErrorCode::ValidationError,
                "'workspace.layout_name' must be a non-empty string");
        }
        ws.layout_name = ln->asString();
    }
    if (const auto* fp = json.findKey("focused_panel"); fp != nullptr) {
        if (!fp->isString()) {
            return core::Result<WorkspaceState>::fail(
                core::ErrorCode::ValidationError,
                "'workspace.focused_panel' must be a string");
        }
        const auto parsed_fp = parseWorkspacePanelSlug(fp->asString());
        if (!parsed_fp.has_value()) {
            return core::Result<WorkspaceState>::fail(
                core::ErrorCode::ValidationError,
                "Unknown workspace panel id: " + fp->asString());
        }
        ws.focused_panel = parsed_fp.value();
    }
    if (const auto* lw = json.findKey("left_dock_width_ratio"); lw != nullptr) {
        auto v = decodeFloat(lw, "workspace.left_dock_width_ratio");
        if (!v) return v.error();
        ws.left_dock_width_ratio = std::clamp(v.value(), 0.08f, 0.45f);
    }
    if (const auto* rw = json.findKey("right_dock_width_ratio"); rw != nullptr) {
        auto v = decodeFloat(rw, "workspace.right_dock_width_ratio");
        if (!v) return v.error();
        ws.right_dock_width_ratio = std::clamp(v.value(), 0.08f, 0.45f);
    }
    if (const auto* bh = json.findKey("bottom_dock_height_ratio"); bh != nullptr) {
        auto v = decodeFloat(bh, "workspace.bottom_dock_height_ratio");
        if (!v) return v.error();
        ws.bottom_dock_height_ratio = std::clamp(v.value(), 0.08f, 0.50f);
    }

    if (const auto* panels_val = json.findKey("panels"); panels_val != nullptr) {
        if (!panels_val->isArray()) {
            return core::Result<WorkspaceState>::fail(
                core::ErrorCode::ValidationError,
                "'workspace.panels' must be an array");
        }
        for (const auto& p_json : panels_val->asArray()) {
            if (!p_json.isObject()) {
                return core::Result<WorkspaceState>::fail(
                    core::ErrorCode::ValidationError,
                    "Each entry in 'workspace.panels' must be an object");
            }
            const auto* id_val = p_json.findKey("id");
            if (id_val == nullptr || !id_val->isString()) {
                return core::Result<WorkspaceState>::fail(
                    core::ErrorCode::ValidationError,
                    "'workspace.panels[].id' must be a string");
            }
            const auto pid = parseWorkspacePanelSlug(id_val->asString());
            if (!pid.has_value()) {
                return core::Result<WorkspaceState>::fail(
                    core::ErrorCode::ValidationError,
                    "Unknown workspace panel slug: " + id_val->asString());
            }
            auto& slot = ws.panels[static_cast<std::size_t>(pid.value())];
            if (const auto* vis = p_json.findKey("visible"); vis != nullptr) {
                if (!vis->isBool()) {
                    return core::Result<WorkspaceState>::fail(
                        core::ErrorCode::ValidationError,
                        "'workspace.panels[].visible' must be a boolean");
                }
                slot.visible = vis->asBool();
            }
            if (const auto* dr = p_json.findKey("dock_region"); dr != nullptr) {
                if (!dr->isString()) {
                    return core::Result<WorkspaceState>::fail(
                        core::ErrorCode::ValidationError,
                        "'workspace.panels[].dock_region' must be a string");
                }
                const auto reg = parseDockRegionSlug(dr->asString());
                if (!reg.has_value()) {
                    return core::Result<WorkspaceState>::fail(
                        core::ErrorCode::ValidationError,
                        "Unknown dock region: " + dr->asString());
                }
                slot.dock_region = reg.value();
            }
            if (const auto* ord = p_json.findKey("tab_order"); ord != nullptr) {
                auto o_res = decodeUint64(ord, "workspace.panels[].tab_order");
                if (!o_res) return o_res.error();
                slot.tab_order = static_cast<std::uint32_t>(std::min<std::uint64_t>(o_res.value(), 1000u));
            }
        }
    }

    if (const auto* areas = json.findKey("area_layout")) {
        auto decoded = AreaLayout::fromJson(*areas);
        if (!decoded) return decoded.error();
        ws.area_layout = std::move(decoded.value());
    }

    if (out_extra_fields != nullptr) {
        captureUnknownFields(
            json,
            {"layout_name", "focused_panel", "left_dock_width_ratio",
             "right_dock_width_ratio", "bottom_dock_height_ratio", "panels", "area_layout"},
            "workspace",
            *out_extra_fields,
            out_warnings);
    }

    return core::Result<WorkspaceState>::ok(std::move(ws));
}

core::Result<std::string> ProjectSerializer::serializeToString(const ProjectDocument& document, bool pretty) {
    return serializeDocumentImpl(document, {}, nullptr, false, pretty);
}

core::Result<ProjectDocument> ProjectSerializer::deserializeFromString(std::string_view json_text) {
    return deserializeDocumentImpl(json_text, {}, nullptr);
}

core::Status ProjectSerializer::saveToFile(
    const ProjectDocument& document,
    const std::filesystem::path& path,
    platform::IFileSystem& file_system) {
    auto json_res = serializeDocumentImpl(document, {}, nullptr, true, true);
    if (!json_res) {
        return json_res.error();
    }
    return file_system.writeTextFile(path, json_res.value());
}

core::Status ProjectSerializer::saveBundleToFile(
    const ProjectDocument& document,
    const std::filesystem::path& fe3d_path,
    platform::IFileSystem& file_system) {
    const std::string stem = fe3d_path.stem().string();
    const std::string bin_filename = (stem.empty() ? std::string("project") : stem) + ".fe3dbin";
    const std::filesystem::path bin_path = fe3d_path.parent_path().empty()
                                               ? std::filesystem::path(bin_filename)
                                               : (fe3d_path.parent_path() / bin_filename);

    BinaryAssetBuilder builder;
    auto json_res = serializeDocumentImpl(document, bin_filename, &builder, true, true);
    if (!json_res) {
        return json_res.error();
    }

    auto bin_status = builder.saveToFile(bin_path, file_system);
    if (!bin_status) {
        return bin_status.error();
    }

    return file_system.writeTextFile(fe3d_path, json_res.value());
}

core::Result<ProjectDocument> ProjectSerializer::loadFromFile(
    const std::filesystem::path& path,
    const platform::IFileSystem& file_system) {
    auto text_res = file_system.readTextFile(path);
    if (!text_res) {
        return text_res.error();
    }
    return deserializeDocumentImpl(text_res.value(), path.parent_path(), &file_system);
}

} // namespace finaleffect::project
