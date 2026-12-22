/// @file
/// Internal: the Test Results and Console lists of the response view.
#pragma once

#include "mr/scripting/api.h"
#include "mr/scripting/script.h"

#include <QListWidget>
#include <vector>

namespace mr::ui {

/// One row per `test()`: `✓ name` or `✗ name — message` (red, `#c00000`), the script that
/// defined it as tooltip.
class TestResultsView : public QListWidget {
    Q_OBJECT
  public:
    /// Creates an empty list.
    explicit TestResultsView(QWidget* parent = nullptr);

    /// Replaces the rows with `results`.
    void setResults(const std::vector<scripting::TestResult>& results);

    /// The tab label for `results`: `Test Results`, or `Test Results (passed/total)`.
    [[nodiscard]] static QString title(const std::vector<scripting::TestResult>& results);
};

/// The lines scripts wrote through `console.*`, read-only, monospace: `[info]`, `[warn]` and
/// `[error]` prefixes, plain for `log`, the script as tooltip.
class ConsoleView : public QListWidget {
    Q_OBJECT
  public:
    /// Creates an empty console.
    explicit ConsoleView(QWidget* parent = nullptr);

    /// Replaces the lines with `lines`.
    void setLines(const std::vector<scripting::ConsoleLine>& lines);
};

} // namespace mr::ui
