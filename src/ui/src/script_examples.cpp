#include "script_examples.h"

#include "mr/ui/code_editor.h"

#include <QAction>
#include <QBoxLayout>
#include <QMenu>
#include <QPointer>
#include <QTextBlock>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

namespace mr::ui::detail {

const std::vector<ScriptExample>& scriptExamples() {
    // The scripting tutorial (docs/manual/06-scripting-tutorial.md) quotes these texts verbatim.
    static const std::vector<ScriptExample> examples{
        {.title = QStringLiteral("Set a header"),
         .kind = ScriptKind::PreRequest,
         .code = QStringLiteral("// Add a header to this request before it is sent\n"
                                "req.headers.set('X-Request-Id', crypto.randomUUID());\n")},
        {.title = QStringLiteral("Set a variable"),
         .kind = ScriptKind::PreRequest,
         .code = QStringLiteral(
             "// Store a value in the active environment; requests use it as {{run_started}}\n"
             "env.set('run_started', new Date().toISOString());\n")},
        {.title = QStringLiteral("Sign with HMAC"),
         .kind = ScriptKind::PreRequest,
         .code =
             QStringLiteral("// Sign the body with HMAC-SHA256 under the signing_key variable\n"
                            "const signature = crypto.hmac('sha256', env.get('signing_key') ?? '', "
                            "req.body.get() ?? '');\n"
                            "req.headers.set('X-Signature', signature);\n")},
        {.title = QStringLiteral("Check the status"),
         .kind = ScriptKind::Test,
         .code = QStringLiteral("// Pass when the server answered 200\n"
                                "test('status is 200', () => {\n"
                                "  expect(res.status).toBe(200);\n"
                                "});\n")},
        {.title = QStringLiteral("Read a JSON field"),
         .kind = ScriptKind::Test,
         .code = QStringLiteral("// Parse the JSON body and check one of its fields\n"
                                "test('body has an id', () => {\n"
                                "  const body = res.json();\n"
                                "  expect(body).toHaveProperty('id');\n"
                                "  console.log('id is', body.id);\n"
                                "});\n")},
        {.title = QStringLiteral("Save a value into a variable"),
         .kind = ScriptKind::Test,
         .code = QStringLiteral(
             "// Keep the id from the response; later requests use it as {{user_id}}\n"
             "env.set('user_id', res.json().id);\n")},
        {.title = QStringLiteral("Chain a token to the next request"),
         .kind = ScriptKind::Test,
         .code = QStringLiteral(
             "// Save the token from the response; the next request sends {{auth_token}}\n"
             "test('response has a token', () => {\n"
             "  const token = res.json().token;\n"
             "  expect(token).toBeDefined();\n"
             "  env.set('auth_token', token);\n"
             "});\n")},
        {.title = QStringLiteral("Check the response time"),
         .kind = ScriptKind::Test,
         .code = QStringLiteral("// Fail when the response took 500 ms or more\n"
                                "test('responds in under 500 ms', () => {\n"
                                "  expect(res.time).toBeLessThan(500);\n"
                                "});\n")},
    };
    return examples;
}

QToolButton* addInsertExampleButton(CodeEditor* editor, ScriptKind kind) {
    auto* button = new QToolButton;
    button->setObjectName(QStringLiteral("insertExample"));
    button->setText(QStringLiteral("Insert example"));
    button->setToolTip(QStringLiteral("Insert an example script at the cursor (it does not run)"));
    button->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(button);
    const QPointer<CodeEditor> target(editor);
    for (const ScriptExample& example : scriptExamples()) {
        if (example.kind != kind) {
            continue;
        }
        QAction* action = menu->addAction(example.title);
        // The table is static: the reference stays valid.
        QObject::connect(action, &QAction::triggered, editor, [target, &example] {
            if (target != nullptr) {
                insertExample(target, example);
                target->setFocus();
            }
        });
    }
    button->setMenu(menu);

    QWidget* page = editor->parentWidget();
    auto* layout = page != nullptr ? qobject_cast<QBoxLayout*>(page->layout()) : nullptr;
    const int at = layout != nullptr ? layout->indexOf(editor) : -1;
    if (at >= 0) {
        layout->insertWidget(at, button, 0, Qt::AlignLeft);
    } else {
        button->setParent(page);
    }
    return button;
}

QWidget* scriptEditorPage(CodeEditor* editor, ScriptKind kind) {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addWidget(editor, 1);
    addInsertExampleButton(editor, kind);
    return page;
}

void insertExample(CodeEditor* editor, const ScriptExample& example) {
    QTextCursor cursor = editor->textCursor();
    cursor.beginEditBlock();
    cursor.removeSelectedText();
    QString text = example.code;
    if (!text.endsWith(QLatin1Char('\n'))) {
        text += QLatin1Char('\n');
    }
    if (!cursor.atBlockStart()) {
        text.prepend(QLatin1Char('\n'));
    }
    cursor.insertText(text);
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
}

} // namespace mr::ui::detail
