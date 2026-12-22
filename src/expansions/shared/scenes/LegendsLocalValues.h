#pragma once

#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

namespace gdl::game {

template <class Owner, auto... Members> class LegendsLocalValues {
public:
    void save(const Owner& owner) {
        if (!m_values) {
            m_values.emplace((owner.*Members)...);
        } else {
            *m_values = std::tie((owner.*Members)...);
        }
    }

    void restore(Owner& owner) const { std::tie((owner.*Members)...) = *m_values; }

private:
    using State = std::tuple<std::remove_cvref_t<decltype(std::declval<Owner&>().*Members)>...>;
    std::optional<State> m_values;
};

}
