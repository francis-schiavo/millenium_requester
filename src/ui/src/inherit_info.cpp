#include "inherit_info.h"

#include "mr/core/collection.h"
#include "mr/core/inherit.h"
#include "mr/core/model.h"
#include "mr/core/oauth2.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

/// A layer that can provide settings: a folder (nearest first) or the collection.
struct Layer {
    const core::Auth* auth;
    const core::Options* options;
    QString name;
};

template <class T>
QString sourceOf(const std::vector<Layer>& layers, std::optional<T> core::Options::* field) {
    for (const Layer& layer : layers) {
        if ((layer.options->*field).has_value()) {
            return layer.name;
        }
    }
    return {};
}

} // namespace

InheritedSettings inheritedAbove(const core::Collection& c, const core::ItemPath& itemPath) {
    std::vector<Layer> layers;
    for (std::size_t k = 1; k < itemPath.size(); ++k) {
        const core::ItemPath prefix(itemPath.begin(), itemPath.begin() + static_cast<long>(k));
        const core::Folder* folder = core::findFolder(c, prefix);
        if (folder == nullptr) {
            break;
        }
        layers.push_back({&folder->auth, &folder->defaults, QString::fromStdString(folder->name)});
    }
    std::ranges::reverse(layers);
    layers.push_back({&c.auth, &c.defaults, QString::fromStdString(c.name)});

    InheritedSettings out;
    core::AuthSource source = core::effectiveAuthSource(c, itemPath, core::Auth{});
    out.auth = std::move(source.auth);
    out.authOwner = std::move(source.owner);
    out.authOwnerLabel = std::move(source.ownerLabel);
    out.itemOwner = core::ownerKey(itemPath);
    out.authSource = layers.back().name;
    for (const Layer& layer : layers) {
        if (layer.auth->kind != core::AuthKind::Inherit) {
            out.authSource = layer.name;
            break;
        }
    }
    out.options = core::effectiveOptions(c, itemPath, core::Options{});
    out.optionSources = {
        .followRedirects = sourceOf(layers, &core::Options::followRedirects),
        .timeout = sourceOf(layers, &core::Options::timeoutMs),
        .verifyTls = sourceOf(layers, &core::Options::verifyTls),
        .clientCert = sourceOf(layers, &core::Options::clientCert),
        .proxy = sourceOf(layers, &core::Options::proxy),
    };
    return out;
}

} // namespace mr::ui
