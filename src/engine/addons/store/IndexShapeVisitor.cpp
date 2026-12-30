#include "engine/addons/store/IndexShapeVisitor.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4702)
#endif
#include <nlohmann/json.hpp>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

using Json = nlohmann::ordered_json;

constexpr usize kDepthOfTheIndex = 1;
constexpr usize kDepthOfTheList = 2;

class ShapeEventVisitor final : public nlohmann::json_sax<Json> {
public:
    bool null() override { return beginValue(); }
    bool boolean([[maybe_unused]] bool value) override { return beginValue(); }
    bool number_integer([[maybe_unused]] number_integer_t value) override { return beginValue(); }
    bool number_unsigned([[maybe_unused]] number_unsigned_t value) override { return beginValue(); }
    bool number_float([[maybe_unused]] number_float_t value,
                      [[maybe_unused]] const string_t& text) override {
        return beginValue();
    }
    bool string([[maybe_unused]] string_t& value) override { return beginValue(); }
    bool binary([[maybe_unused]] binary_t& value) override { return beginValue(); }

    bool start_array([[maybe_unused]] std::size_t count) override { return open(false); }
    bool end_array() override { return close(); }
    bool start_object([[maybe_unused]] std::size_t count) override { return open(true); }
    bool end_object() override {
        std::vector<std::string>& keys = m_open.back().keys;
        std::ranges::sort(keys);
        if (std::ranges::adjacent_find(keys) != keys.end()) {
            noteRepeatedKey();
        }
        return close();
    }

    bool key(string_t& name) override {
        if (m_open.size() == kDepthOfTheIndex) {
            m_isInPackages = name == StoreIndexKeys::kPackages;
        }
        std::vector<std::string>& keys = m_open.back().keys;
        keys.push_back(std::move(name));
        return keys.size() <= StoreLimits::kMostObjectMembers || stopWith(IndexDamage::Members);
    }

    bool parse_error([[maybe_unused]] std::size_t position,
                     [[maybe_unused]] const std::string& lastToken,
                     [[maybe_unused]] const nlohmann::detail::exception& error) override {
        return stopWith(IndexDamage::Json);
    }

    IndexShape takeShape() { return std::move(m_shape); }

private:
    struct Container {
        bool isObject = false;
        std::vector<std::string> keys;
    };

    bool stopWith(IndexDamage damage) {
        m_shape.damage = damage;
        return false;
    }

    bool isInTheList() const {
        return m_isInPackages && m_open.size() >= kDepthOfTheList &&
               !m_open.at(kDepthOfTheList - 1).isObject;
    }

    bool beginValue() {
        if (isInTheList() && m_open.size() == kDepthOfTheList) {
            ++m_elements;
        }
        return true;
    }

    bool open(bool isObject) {
        beginValue();
        if (m_open.size() == StoreLimits::kDeepestIndexJson) {
            return stopWith(IndexDamage::Depth);
        }
        m_open.emplace_back().isObject = isObject;
        return true;
    }

    bool close() {
        m_open.pop_back();
        return true;
    }

    void noteRepeatedKey() {
        if (!isInTheList()) {
            m_shape.repeatsAKey = true;
            return;
        }
        const usize element = m_elements - 1;
        if (m_shape.brokenElements.empty() || m_shape.brokenElements.back() != element) {
            m_shape.brokenElements.push_back(element);
        }
    }

    IndexShape m_shape;
    std::vector<Container> m_open;
    bool m_isInPackages = false;
    usize m_elements = 0;
};

} // namespace

IndexShape IndexShapeVisitor::visit(std::string_view text) {
    if (text.contains('\0')) {
        return {.damage = IndexDamage::Json, .repeatsAKey = false, .brokenElements = {}};
    }
    ShapeEventVisitor events;
    Json::sax_parse(text, &events);
    return events.takeShape();
}

} // namespace gdl
