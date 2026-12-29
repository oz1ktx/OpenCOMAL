#include "direct_command_panel.h"

#include <qtermwidget.h>
#include <QVBoxLayout>
#include <QMenu>
#include <QAction>
#include <QFileDialog>
#include <QApplication>
#include <QClipboard>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QSocketNotifier>
#include <QStyle>
#include <QTimer>

#include <cerrno>
#include <cmath>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

namespace {

constexpr int kProgramColumns = 80;
constexpr int kProgramLines = 24;
constexpr int kTerminalMargin = 4;
const QString kCommandPrompt = QStringLiteral("> ");

qreal textWidth(QFont font, bool bold)
{
    font.setBold(bold);
    return QFontMetricsF(font).horizontalAdvance(QString(kProgramColumns, QLatin1Char('M')));
}

/// Whether a full line of bold text is as wide as normal text. The terminal
/// takes its cell width from the normal font but draws bold text in runs, so
/// any difference adds up along the line and the cursor drifts off the text.
bool boldFitsCells(const QFont &font)
{
    return std::abs(textWidth(font, true) - textWidth(font, false)) < 1.0;
}

/// Make the pty pass bytes through unchanged and never block the writer.
void configureTerminalPty(int fd)
{
    termios settings{};
    if (::tcgetattr(fd, &settings) == 0) {
        settings.c_oflag &= ~static_cast<tcflag_t>(OPOST);
        ::tcsetattr(fd, TCSANOW, &settings);
    }
    const int flags = ::fcntl(fd, F_GETFL);
    if (flags >= 0) {
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

} // namespace

DirectCommandPanel::DirectCommandPanel(QWidget *parent)
    : QWidget(parent)
    , lineEditor_([this](const QString &text) { writeTerminal(text); output_->scrollToEnd(); },
                  [this](const QString &line) { lineFinished(line); })
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);

    // Terminal-emulation output area. Teletype mode accepts data from the
    // application without starting a shell process.
    output_ = new QTermWidget(0, this);
    setTerminalFont(QFont("Monospace", 10));
    output_->setScrollBarPosition(QTermWidget::ScrollBarRight);
    output_->setHistorySize(2000);
    output_->setMargin(kTerminalMargin);
    output_->setConfirmMultilinePaste(false);   // a warning meant for shells
    applyColorScheme(defaultColorScheme());
    output_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(output_, &QTermWidget::customContextMenuRequested,
            this,    &DirectCommandPanel::showOutputContextMenu);
    output_->startTerminalTeletype();
    if (const int fd = output_->getPtySlaveFd(); fd >= 0) {
        configureTerminalPty(fd);
        terminalWritable_ = new QSocketNotifier(fd, QSocketNotifier::Write, this);
        terminalWritable_->setEnabled(false);
        connect(terminalWritable_, &QSocketNotifier::activated, this, &DirectCommandPanel::flushTerminal);
    }
    layout->addWidget(output_, /*stretch=*/1);
    terminalDisplay()->installEventFilter(this);

    // In teletype mode keystrokes are not echoed or sent anywhere by the
    // widget itself; they arrive here and go to a running program only.
    // So do the terminal's replies to queries such as the cursor position.
    connect(output_, &QTermWidget::sendData, this, [this](const char *data, int length) {
        if (length <= 0) {
            return;
        }
        const QByteArray bytes(data, length);
        if (lineEditor_.takeReply(bytes)) {
            return;   // a late answer to the line editor's position request
        }
        if (programKeyboard_) {
            emit programKeys(bytes);
        } else if (comalProgram_ || readingCommand_) {
            lineEditor_.feed(bytes);
        }
    });

    appendOutput(tr("OpenCOMAL. Type a direct command, or RUN the program in the editor.\n"));
    showPrompt();
}

void DirectCommandPanel::writeTerminal(const QString &text)
{
    if (!terminalWritable_) {
        return;
    }
    QByteArray bytes = text.toUtf8();
    if (!programKeyboard_) {
        // COMAL output uses LF as "new line". CP/M programs send CR
        // themselves and use a bare LF to move straight down.
        bytes.replace('\n', "\r\n");
    }
    if (!bytes.isEmpty()) {
        atLineStart_ = bytes.endsWith('\n');
    }
    pendingOutput_ += bytes;
    flushTerminal();
}

void DirectCommandPanel::flushTerminal()
{
    while (!pendingOutput_.isEmpty()) {
        const ssize_t written = ::write(output_->getPtySlaveFd(), pendingOutput_.constData(),
                                        static_cast<size_t>(pendingOutput_.size()));
        if (written > 0) {
            pendingOutput_.remove(0, written);
        } else if (written < 0 && errno == EINTR) {
            continue;
        } else {
            if (written == 0 || errno != EAGAIN) {
                pendingOutput_.clear();   // the pty is gone
            }
            break;
        }
    }
    terminalWritable_->setEnabled(!pendingOutput_.isEmpty());
}

void DirectCommandPanel::appendOutput(const QString &text)
{
    if (readingCommand_) {
        // Output that arrives at the prompt (a RUN banner, a SPAWNed
        // procedure) goes where the prompt was, and the prompt follows it.
        lineEditor_.erase();
        writeTerminal(text);
        if (!atLineStart_) {
            writeTerminal(QStringLiteral("\n"));
        }
        writeTerminal(kCommandPrompt);
        lineEditor_.restart();
        output_->scrollToEnd();
        return;
    }
    // Only SPAWNed procedures can print while INPUT waits.
    lineEditor_.moveToEnd();
    writeTerminal(text);
    lineEditor_.restart();
    output_->scrollToEnd();
}

void DirectCommandPanel::clearOutputPanel()
{
    clearOutput();
}

void DirectCommandPanel::showPrompt()
{
    if (readingCommand_ || comalProgram_ || programKeyboard_) {
        return;
    }
    if (!atLineStart_) {
        writeTerminal(QStringLiteral("\n"));
    }
    writeTerminal(kCommandPrompt);
    output_->scrollToEnd();
    inputPrompt_ = kCommandPrompt;
    readingCommand_ = true;
    lineEditor_.begin(output_->screenColumnsCount(), output_->screenLinesCount(), &history_);
}

void DirectCommandPanel::lineFinished(const QString &line)
{
    if (!readingCommand_) {
        emit inputEntered(line);
        return;
    }
    readingCommand_ = false;
    if (line.trimmed().isEmpty()) {
        showPrompt();
        return;
    }
    emit lineEntered(line);
}

void DirectCommandPanel::beginLineProgram()
{
    if (readingCommand_) {
        lineEditor_.discard();   // the program's output starts where the prompt was
        readingCommand_ = false;
    }
    comalProgram_ = true;
}

void DirectCommandPanel::endProgram()
{
    if (!readingCommand_) {
        lineEditor_.cancel();
    }
    comalProgram_ = false;
    showPrompt();
}

void DirectCommandPanel::cancelInput()
{
    if (!readingCommand_) {
        lineEditor_.cancel();
    }
}

void DirectCommandPanel::requestLine(const QString &prompt)
{
    beginLineProgram();
    inputPrompt_ = prompt;
    focusTerminal();
    lineEditor_.begin(output_->screenColumnsCount(), output_->screenLinesCount());
}

void DirectCommandPanel::showOutputContextMenu(const QPoint &pos)
{
    QMenu menu(this);

    QAction *copyAct = menu.addAction(tr("&Copy"));
    copyAct->setShortcut(QKeySequence::Copy);
    copyAct->setEnabled(!output_->selectedText().isEmpty());
    connect(copyAct, &QAction::triggered, output_, &QTermWidget::copyClipboard);

    menu.addSeparator();

    QAction *clearAct = menu.addAction(tr("C&lear"));
    clearAct->setEnabled(true);
    connect(clearAct, &QAction::triggered, this, &DirectCommandPanel::clearOutput);

    menu.addSeparator();

    QAction *saveAct = menu.addAction(tr("&Save Output..."));
    saveAct->setEnabled(true);
    connect(saveAct, &QAction::triggered, this, &DirectCommandPanel::saveOutput);

    menu.exec(output_->mapToGlobal(pos));
}

void DirectCommandPanel::clearOutput()
{
    // Through the pty like everything else, so text written before the
    // clear, but not yet read by the terminal, is cleared too: home, erase
    // the screen, erase the scrollback.
    writeTerminal(QStringLiteral("\x1b[H\x1b[2J\x1b[3J"));
    atLineStart_ = true;
    if (isReadingLine()) {
        writeTerminal(inputPrompt_);
        lineEditor_.restart();
    }
}

void DirectCommandPanel::saveOutput()
{
    QString path = QFileDialog::getSaveFileName(this, tr("Save Output"),
                                                QString(), tr("Text Files (*.txt);;All Files (*)"));
    if (path.isEmpty()) return;

    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        file.write(output_->selectedText(true).toUtf8());
    }
}

void DirectCommandPanel::setProgramKeyboard(bool enabled)
{
    if (programKeyboard_ && !enabled) {
        // Undo what a full-screen program may have left behind: scroll region
        // (resetting it homes the cursor, hence save/restore), attributes,
        // line-drawing character set, hidden cursor.
        writeTerminal(QStringLiteral("\x1b" "7\x1b[r\x1b" "8\x1b[0m\x1b(B\x0f\x1b[?25h"));
    }
    if (enabled && readingCommand_) {
        lineEditor_.discard();
        readingCommand_ = false;
    }
    programKeyboard_ = enabled;
    updateTerminalMinimumSize();
    if (enabled) {
        focusTerminal();
    }
}

bool DirectCommandPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (programKeyboard_ && event->type() == QEvent::ShortcutOverride) {
        // CP/M editors (WordStar, Turbo Pascal) are driven by control keys
        // that the IDE also uses: ^S, ^X, ^F, ^Q... Accepting the override
        // makes Qt deliver the key to the terminal.
        const auto *key = static_cast<QKeyEvent *>(event);
        if (key->modifiers() == Qt::ControlModifier && key->key() >= Qt::Key_At && key->key() <= Qt::Key_Underscore) {
            event->accept();
            return true;
        }
    }
    if (isReadingLine() && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        // Copy and Paste act on the terminal here, not on the editor.
        auto *key = static_cast<QKeyEvent *>(event);
        const bool copy = key->matches(QKeySequence::Copy);
        if (copy || key->matches(QKeySequence::Paste)) {
            event->accept();
            if (event->type() == QEvent::KeyPress && !copy) {
                output_->pasteClipboard();
            } else if (event->type() == QEvent::KeyPress && !output_->selectedText().isEmpty()) {
                output_->copyClipboard();
            }
            return true;
        }
    }
    if (isReadingLine() && event->type() == QEvent::Resize) {
        // Once the terminal has handled it.
        QTimer::singleShot(0, this, [this] {
            lineEditor_.resized(output_->screenColumnsCount(), output_->screenLinesCount());
        });
    }
    return QWidget::eventFilter(watched, event);
}

void DirectCommandPanel::updateTerminalMinimumSize()
{
    if (!programKeyboard_) {
        output_->setMinimumSize(0, 0);
        return;
    }
    // Full-screen CP/M programs assume an 80x24 terminal. The extra half
    // cell absorbs rounding in the widget's own cell size calculation.
    const int scrollBar = style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    const int width = static_cast<int>(
        std::ceil((kProgramColumns + 0.5) * cellSize_.width()));
    const int height = static_cast<int>(std::ceil((kProgramLines + 0.5) * cellSize_.height()));
    output_->setMinimumSize(width + scrollBar + 2 * kTerminalMargin, height + 2 * kTerminalMargin);
}

void DirectCommandPanel::focusTerminal()
{
    output_->setFocus();
}

void DirectCommandPanel::setTerminalFont(const QFont &font)
{
    output_->setTerminalFont(font);

    // The widget forces full hinting, which rounds glyph widths to whole
    // pixels, and takes its cell size from the result.
    QFont used = output_->getTerminalFont();
    cellSize_ = QSize(qRound(textWidth(used, false) / kProgramColumns), QFontMetrics(used).height());

    if (!boldFitsCells(used)) {
        // The two weights were rounded differently (Noto Sans Mono 12: 10 and
        // 11). Paint with the unhinted font, padded to exactly one cell.
        used.setHintingPreference(QFont::PreferNoHinting);
        used.setLetterSpacing(QFont::AbsoluteSpacing, 0);
        used.setLetterSpacing(QFont::AbsoluteSpacing,
                              cellSize_.width() - textWidth(used, false) / kProgramColumns);
        terminalDisplay()->setFont(used);
    }
    // Last resort: highlight by colour only, never at the cost of alignment.
    output_->setBoldIntense(boldFitsCells(used));
}

QWidget *DirectCommandPanel::terminalDisplay() const
{
    return output_->focusProxy() ? output_->focusProxy() : output_;
}

void DirectCommandPanel::applyFont(const QFont &font)
{
    setTerminalFont(font);
    updateTerminalMinimumSize();
}

QString DirectCommandPanel::defaultColorScheme()
{
    return QStringLiteral("Nord");
}

void DirectCommandPanel::applyColorScheme(const QString &name)
{
    const QStringList available = QTermWidget::availableColorSchemes();
    const QString scheme = available.contains(name) ? name : defaultColorScheme();
    if (available.contains(scheme)) {
        output_->setColorScheme(scheme);
    }
}
