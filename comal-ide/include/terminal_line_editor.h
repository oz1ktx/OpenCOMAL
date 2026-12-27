#pragma once

#include <QByteArray>
#include <QString>

#include <functional>
#include <string>
#include <vector>

/// Edits one line of text at the cursor of a VT100 terminal (COMAL INPUT and
/// the direct command prompt).
///
/// The line starts wherever the program left the cursor, so begin() first
/// asks the terminal for the cursor position (ESC [6n). The reply comes back
/// through feed(), like keys do; keys that arrive earlier wait for it.
/// Positions are then computed from the start, which keeps editing correct
/// when the line wraps or the screen scrolls.
class TerminalLineEditor {
public:
    /// @p write sends text to the terminal, @p finished gets the line on Return.
    TerminalLineEditor(std::function<void(const QString &)> write,
                       std::function<void(const QString &)> finished);

    /// Start reading a line. Input typed ahead is used first. With a
    /// @p history, Up and Down recall its lines and a new line is added to it.
    void begin(int columns, int rows, std::vector<QString> *history = nullptr);

    /// Stop reading and forget the line and any input typed ahead.
    void cancel();

    /// Bytes from the terminal: keys, pasted text, or the position reply.
    /// While no line is being read they are kept for the next one.
    void feed(const QByteArray &bytes);

    /// Use @p bytes if they are the reply to a position request; replies can
    /// still arrive after the line was cancelled.
    bool takeReply(const QByteArray &bytes);

    /// The terminal changed size: find out where the line is now.
    void resized(int columns, int rows);

    /// Leave the line before other text is written to the terminal.
    void moveToEnd();

    /// Something else was written, or the screen was cleared: show the line
    /// again where the cursor is now.
    void restart();

    /// Remove the line and whatever is before it on its first row (the
    /// prompt) from the screen, and leave the cursor where that row starts.
    /// The text is kept: restart() shows it again.
    void erase();

    /// Erase the line from the screen and stop reading, forgetting the text
    /// and any input typed ahead.
    void discard();

    bool isActive() const { return state_ != State::Idle; }

private:
    enum class State { Idle, AwaitingPosition, Editing };

    void requestPosition(bool cursorAtStart);
    void positionReceived(int row, int column);
    void processPending();
    bool processKey();   // one key from pending_; false when the line is done
    void insert(char32_t ch);
    void erase(std::size_t index);
    void recall(int step);   // Up (-1) and Down (+1) in the history
    void redraw();
    void makeRoom();
    bool fits(std::size_t length) const;
    QString moveTo(std::size_t index) const;

    std::function<void(const QString &)> write_;
    std::function<void(const QString &)> finished_;
    State state_{State::Idle};
    QByteArray pending_;
    std::u32string text_;
    std::size_t cursor_{0};
    std::size_t dirtyFrom_{0};     // first character that needs repainting
    std::size_t paintedLength_{0};
    bool cursorAtStart_{true};     // what the awaited position refers to
    int awaitedReplies_{0};        // position requests not answered yet
    std::vector<QString> *history_{nullptr};
    std::size_t historyIndex_{0};  // history_->size() while on the new line
    std::u32string draft_;         // the new line, while an older one is shown
    int columns_{80};
    int rows_{24};
    int startRow_{1};              // 1-based, like the terminal's
    int startColumn_{1};
};
