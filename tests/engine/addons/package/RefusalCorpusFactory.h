#pragma once

#include <string>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/core/Types.h"

namespace gdl::test {

struct CorpusVector {
    std::string name;
    AddonCode code = AddonCode::End;
    AddonWord word = AddonWord::End;
    u32 revision = 1;
};

std::vector<RefusalVector> containerCorpus();
std::vector<RefusalVector> partNameCorpus();
std::vector<RefusalVector> identityCorpus();
std::vector<RefusalVector> strictJsonCorpus();
std::vector<RefusalVector> manifestCorpus();
std::vector<RefusalVector> definitionCorpus();
std::vector<CorpusVector> folderCorpus();

class RefusalCorpusFactory {
public:
    static std::vector<CorpusVector> create();
};

} // namespace gdl::test
