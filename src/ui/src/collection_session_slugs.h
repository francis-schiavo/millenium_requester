/// @file
/// Slug reservation shared by the `CollectionSession` sources (a member template).
#pragma once

#include "collection_session_util.h"
#include "mr/storage/store.h"
#include "mr/ui/collection_session.h"

#include <string>
#include <string_view>
#include <utility>

namespace mr::ui {

using detail::kReservedMarker;

/// Runs `op` (a core tree operation on `model_` inside `folder`) while placeholder requests
/// occupy every name in use on disk there (except the files of `except`), so a new slug never
/// adopts or overwrites a file the app did not write.
template <class Op>
auto CollectionSession::withReservedSlugs(const core::ItemPath& folder, std::string_view except,
                                          Op op) {
    if (core::Folder* f = core::findFolder(model_, folder); f != nullptr) {
        for (auto& slug : storage::namesInUse(dirOf(folder), except)) {
            core::RequestItem placeholder;
            placeholder.slug = std::move(slug);
            placeholder.name = kReservedMarker;
            f->requests.push_back(std::move(placeholder));
        }
    }
    auto result = op();
    if (core::Folder* f = core::findFolder(model_, folder); f != nullptr) {
        std::erase_if(f->requests,
                      [](const core::RequestItem& r) { return r.name == kReservedMarker; });
    }
    return result;
}

} // namespace mr::ui
