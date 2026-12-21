#pragma once

#include <memory>
#include <utility>

namespace gdl::game {

template <class Session> class LegendsCoinRoomMemento {
public:
    void leave(std::unique_ptr<Session>& play, bool parks) {
        if (parks) {
            m_source = std::move(play);
        } else {
            m_source.reset();
        }
    }

    bool holds() const { return m_source != nullptr; }

    bool resume(std::unique_ptr<Session>& play) {
        if (!m_source) {
            return false;
        }
        play = std::exchange(m_source, nullptr);
        return true;
    }

    void drop() { m_source.reset(); }

private:
    std::unique_ptr<Session> m_source;
};

} // namespace gdl::game
