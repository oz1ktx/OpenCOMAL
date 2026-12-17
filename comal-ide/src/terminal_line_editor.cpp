#include "terminal_line_editor.h"

#include <QRegularExpression>

#include <algorithm>
#include <utility>

TerminalLineEditor::TerminalLineEditor(std::function<void(const QString &)> write,
                                       std::function<void(const QString &)> finished)
    : write_(std::move(write)), finished_(std::move(finished))
{
}

void TerminalLineEditor::begin(int columns, int rows)
{
    columns_ = std::max(1, columns);
    rows_ = std::max(1, rows);
    text_.clear();
    cursor_ = 0;
    paintedLength_ = 0;
    requestPosition(true);
}

void TerminalLineEditor::cancel()
{
    moveToEnd();
    if (isActive()) {
        write_(QStringLiteral("\n"));
    }
    state_ = State::Idle;
    pending_.clear();
}

void TerminalLineEditor::resized(int columns, int rows)
{
    if (!isActive()) {
        return;
    }
    columns_ = std::max(1, columns);
    rows_ = std::max(1, rows);
    requestPosition(state_ == State::AwaitingPosition ? cursorAtStart_ : false);
}

void TerminalLineEditor::moveToEnd()
{
    if (state_ == State::Editing) {
        write_(moveTo(text_.size()));
    }
}

void TerminalLineEditor::restart()
{
    if (isActive()) {
        paintedLength_ = 0;
        requestPosition(true);
    }
}

void TerminalLineEditor::requestPosition(bool cursorAtStart)
{
    cursorAtStart_ = cursorAtStart;
    state_ = State::AwaitingPosition;
    write_(QStringLiteral("\x1b[6n"));
}

void TerminalLineEditor::positionReceived(int row, int column)
{
    const int offset = cursorAtStart_ ? 0 : static_cast<int>(cursor_);
    const int start = std::max(0, (row - 1) * columns_ + (column - 1) - offset);
    startRow_ = start / columns_ + 1;
    startColumn_ = start % columns_ + 1;
    state_ = State::Editing;
    dirtyFrom_ = 0;
    if (!text_.empty()) {
        redraw();
    }
    processPending();
}

void TerminalLineEditor::feed(const QByteArray &bytes)
{
    if (state_ == State::AwaitingPosition) {
        // The terminal sends its reply in one piece, separate from keys.
        static const QRegularExpression reply(QStringLiteral("^\x1b\\[(\\d+);(\\d+)R$"));
        const auto match = reply.match(QString::fromLatin1(bytes));
        if (match.hasMatch()) {
            positionReceived(match.captured(1).toInt(), match.captured(2).toInt());
            return;
        }
    }
    pending_ += bytes;
    if (state_ == State::Editing) {
        processPending();
    }
}

void TerminalLineEditor::processPending()
{
    dirtyFrom_ = text_.size();
    bool reading = true;
    while (reading && !pending_.isEmpty()) {
        reading = processKey();
    }
    redraw();
    if (!reading) {
        write_(moveTo(text_.size()) + QLatin1Char('\n'));
        state_ = State::Idle;
        finished_(QString::fromUcs4(text_.data(), static_cast<qsizetype>(text_.size())));
    }
}

bool TerminalLineEditor::processKey()
{
    const auto take = [this](qsizetype count) {
        const QByteArray taken = pending_.left(count);
        pending_.remove(0, count);
        return taken;
    };
    const auto lead = static_cast<unsigned char>(pending_[0]);

    if (lead == '\r' || lead == '\n') {
        take(1);
        return false;
    }
    if (lead == '\b' || lead == 0x7F) {
        take(1);
        if (cursor_ > 0) {
            erase(--cursor_);
        }
        return true;
    }
    if (lead == 0x1B) {
        if (pending_.size() < 2 || (pending_[1] != '[' && pending_[1] != 'O')) {
            take(1);   // a lone Escape does nothing
            return true;
        }
        qsizetype end = 2;   // parameters, then one final byte
        while (end < pending_.size() && (pending_[end] < '@' || pending_[end] > '~')) {
            ++end;
        }
        const QByteArray key = take(end + 1).mid(2);
        if (key == "D") {
            cursor_ -= cursor_ > 0 ? 1 : 0;
        } else if (key == "C") {
            cursor_ += cursor_ < text_.size() ? 1 : 0;
        } else if (key == "H" || key == "1~") {
            cursor_ = 0;
        } else if (key == "F" || key == "4~") {
            cursor_ = text_.size();
        } else if (key == "3~" && cursor_ < text_.size()) {
            erase(cursor_);
        }
        return true;
    }
    if (lead == '\t') {
        take(1);
        insert(U' ');
        return true;
    }
    if (lead < 0x20) {
        take(1);
        return true;
    }

    const qsizetype length = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
    for (const char32_t ch : QString::fromUtf8(take(length)).toUcs4()) {
        insert(ch);
    }
    return true;
}

void TerminalLineEditor::insert(char32_t ch)
{
    if (!fits(text_.size() + 1)) {
        write_(QStringLiteral("\a"));
        return;
    }
    dirtyFrom_ = std::min(dirtyFrom_, cursor_);
    text_.insert(cursor_++, 1, ch);
}

void TerminalLineEditor::erase(std::size_t index)
{
    dirtyFrom_ = std::min(dirtyFrom_, index);
    text_.erase(index, 1);
}

/// The line and the cursor after it must fit on the screen.
bool TerminalLineEditor::fits(std::size_t length) const
{
    return startColumn_ - 1 + static_cast<int>(length) < columns_ * rows_;
}

/// Scroll the screen up when the line grows past the bottom.
void TerminalLineEditor::makeRoom()
{
    const int lastRow = startRow_ + (startColumn_ - 1 + static_cast<int>(text_.size())) / columns_;
    if (lastRow > rows_) {
        write_(QStringLiteral("\x1b[%1;1H").arg(rows_) + QString(lastRow - rows_, QLatin1Char('\n')));
        startRow_ -= lastRow - rows_;
    }
}

void TerminalLineEditor::redraw()
{
    makeRoom();
    QString out;
    const std::size_t from = std::min(dirtyFrom_, text_.size());
    if (from < text_.size() || paintedLength_ > text_.size()) {
        out += moveTo(from);
        out += QString::fromUcs4(text_.data() + from, static_cast<qsizetype>(text_.size() - from));
        if (paintedLength_ > text_.size()) {
            out += QString(static_cast<qsizetype>(paintedLength_ - text_.size()), QLatin1Char(' '));
        }
    }
    paintedLength_ = text_.size();
    write_(out + moveTo(cursor_));
}

QString TerminalLineEditor::moveTo(std::size_t index) const
{
    const int offset = startColumn_ - 1 + static_cast<int>(index);
    return QStringLiteral("\x1b[%1;%2H").arg(std::max(1, startRow_ + offset / columns_)).arg(offset % columns_ + 1);
}
