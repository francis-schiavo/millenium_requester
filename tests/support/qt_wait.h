#pragma once

#include <QString>
#include <QTest>
#include <functional>
#include <gtest/gtest.h>

/// Declares `auto* var` for the child of `window` named `name`; a missing widget fails only the
/// calling test (ASSERT semantics, so it must be used directly in a void test body).
// NOLINTBEGIN(bugprone-macro-parentheses): `var` is a declarator name
#define FIND(var, Type, window, name)                                                              \
    auto* var = (window).findChild<Type*>(name);                                                   \
    ASSERT_NE(var, nullptr) << "missing widget " << (name)
// NOLINTEND(bugprone-macro-parentheses)

/// Spins the event loop until `pred` holds, at most `timeoutMs`. On timeout the failure carries
/// `describe()` (the observed state as a QString). Unlike QTRY_*, a timeout fails the GoogleTest
/// test.
template <class Pred, class Describe>
::testing::AssertionResult waitFor(Pred pred, Describe describe, int timeoutMs = 5000) {
    if (QTest::qWaitFor(pred, timeoutMs)) {
        return ::testing::AssertionSuccess();
    }
    return ::testing::AssertionFailure()
           << "timed out after " << timeoutMs << " ms; observed: " << describe().toStdString();
}

/// Waits until the text returned by `text()` contains `needle`.
inline ::testing::AssertionResult waitForContains(std::function<QString()> text,
                                                  const QString& needle, int timeoutMs = 5000) {
    return waitFor([&] { return text().contains(needle); }, [&] { return text(); }, timeoutMs);
}
