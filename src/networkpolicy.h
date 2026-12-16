#pragma once
#include <string_view>

// NM_METERED values for the primary connection and each routed device.
struct NetworkPolicy {
    bool mobileAllowed;
    unsigned primaryCost;
    bool routed = false;
    bool blocked = false;

    static bool unmetered(unsigned value) {
        return value == 2 || value == 4; // NO or GUESS_NO
    }

    void consider(std::string_view type, bool ipv4, bool ipv6, unsigned deviceCost) {
        if (!ipv4 && !ipv6) return;
        routed = true;
        if (type == "gsm" || type == "cdma") {
            blocked |= !mobileAllowed;
        } else {
            blocked |= (type != "802-11-wireless" && type != "802-3-ethernet")
                    || !unmetered(primaryCost) || !unmetered(deviceCost);
        }
    }

    bool allowed() const { return routed && !blocked; }
};
