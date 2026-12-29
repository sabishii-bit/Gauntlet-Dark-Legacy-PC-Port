#include "engine/addons/package/RefusalCorpusFactory.h"

#include <array>

namespace gdl::test {

std::vector<CorpusVector> RefusalCorpusFactory::create() {
    constexpr std::array kPackageCorpora{&containerCorpus,  &partNameCorpus, &identityCorpus,
                                         &strictJsonCorpus, &manifestCorpus, &definitionCorpus};
    std::vector<CorpusVector> corpus = folderCorpus();
    for (const auto corpusOfPackages : kPackageCorpora) {
        for (const RefusalVector& vector : corpusOfPackages()) {
            corpus.push_back({.name = vector.name,
                              .code = vector.code,
                              .word = vector.word,
                              .revision = vector.revision});
        }
    }
    return corpus;
}

} // namespace gdl::test
