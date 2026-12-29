#pragma once

#include <string>
#include <string_view>

namespace gdl::test {

class SampleTextFlyweight {
public:
    static constexpr std::string_view kManifestName = "addon.json";
    static constexpr std::string_view kStagesName = "shared/stages.json";
    static constexpr std::string_view kWalk =
        R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
        R"("title":"Evening Walk","author":"Sample Author",)"
        R"("summary":"A few walkers after two minutes.","license":"CC0-1.0","uses":[],)"
        R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
        R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)"
        R"("settings":[{"name":"crowd","scope":"room","type":"integer","label":"Crowd",)"
        R"("min":1,"max":4,"default":2}]})";
    static constexpr std::string_view kStages =
        R"({"format":1,"levels":{"base:G1":[{"id":"first","after":120,"what":"walker","count":3,)"
        R"("point":[10,0,-4.5]}]}})";

    static std::string changed(std::string_view text, std::string_view sound,
                               std::string_view hostile);
};

} // namespace gdl::test
