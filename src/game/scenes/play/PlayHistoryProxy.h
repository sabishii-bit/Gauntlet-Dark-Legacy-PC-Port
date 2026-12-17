#pragma once
#include "engine/io/LocalRoster.h"
namespace gdl::game {
template <LocalOwner Owner> class PlayHistoryProxy {
public:
    explicit PlayHistoryProxy(Owner& owner) : m_owner(owner) {}
    using LocalSnapshot = typename Owner::LocalSnapshot;
    bool saveLocal(LocalSnapshot& out) const { return local::saveOwner(m_owner, out); }
    bool canRestoreLocal(const LocalSnapshot& saved) const {
        return m_owner.canRestoreLocal(saved);
    }
    bool restoreLocal(const LocalSnapshot& saved) { return m_owner.restoreLocal(saved); }
    bool appendNativeDigest(NativeStateDigest& digest) const {
        return m_owner.appendNativeDigest(digest);
    }
    bool appendLocalDigest(NativeStateDigest& digest, const LocalSnapshot& saved) const {
        return m_owner.appendLocalDigest(digest, saved);
    }

private:
    Owner& m_owner;
};
}
