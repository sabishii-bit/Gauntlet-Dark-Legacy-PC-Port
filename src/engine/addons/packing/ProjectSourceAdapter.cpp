#include "engine/addons/packing/ProjectSourceAdapter.h"

#include <array>
#include <string>
#include <string_view>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

namespace gdl {

ProjectSource ProjectSourceAdapter::read(std::string_view folderPath, const ProjectFile& file,
                                         u64 mostBytes) {
    const std::string name = FileNameTextAdapter::fromBytes(file.name);
    const auto refused = [&](AddonCode code,
                             const std::array<RefusalValue, kMostAddonCodeValues>& values) {
        return ProjectSource{
            .finding = Finding{.path = FindingPlaceAdapter::fileInFolder(folderPath, name),
                               .code = code,
                               .values = values}};
    };
    try {
        FileStream stream(file.path);
        if (stream.size() > mostBytes) {
            return refused(AddonCode::PackSourceSize,
                           {RefusalValue::ofText(name), RefusalValue::ofInteger(stream.size()),
                            RefusalValue::ofInteger(mostBytes)});
        }
        return {.bytes = stream.readExact(static_cast<usize>(stream.size()))};
    } catch (const FileError& error) {
        return refused(AddonCode::FileUnreadable, {RefusalValue{.form = RefusalValueForm::Integer,
                                                                .integer = error.systemError()}});
    }
}

} // namespace gdl
