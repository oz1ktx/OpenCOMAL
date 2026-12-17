#include "qt_io.h"

#include "comal_error.h"

QtIO::QtIO(QObject *parent)
    : QObject(parent)
{
}

void QtIO::print(const std::string &text)
{
    QString qtext = QString::fromStdString(text);
    emit textOutput(qtext);

    // Track text since last newline for the input prompt hint
    QMutexLocker lock(&inputMutex_);
    int lastNl = qtext.lastIndexOf('\n');
    if (lastNl >= 0)
        pendingPrompt_ = qtext.mid(lastNl + 1);
    else
        pendingPrompt_ += qtext;
}

std::string QtIO::readLine()
{
    QMutexLocker reader(&readerMutex_);
    QString prompt;
    {
        QMutexLocker lock(&inputMutex_);
        prompt = pendingPrompt_;
        pendingPrompt_.clear();
        inputAvailable_ = false;
        if (cancelled_)
            throw comal::runtime::EscapeSignal{};
        waiting_ = true;
    }
    emit inputRequested(prompt);

    QMutexLocker lock(&inputMutex_);
    while (!inputAvailable_ && !cancelled_)
        inputReady_.wait(&inputMutex_);

    waiting_ = false;
    if (cancelled_)
        throw comal::runtime::EscapeSignal{};
    return inputLine_.toStdString();
}

void QtIO::clearScreen()
{
    emit screenCleared();
}

void QtIO::setCursor(int row, int col)
{
    emit cursorMoved(row, col);
}

void QtIO::provideInput(const QString &line)
{
    QMutexLocker lock(&inputMutex_);
    if (!waiting_)
        return;
    inputLine_ = line;
    inputAvailable_ = true;
    inputReady_.wakeOne();
}

void QtIO::cancelInput()
{
    QMutexLocker lock(&inputMutex_);
    cancelled_ = true;
    inputReady_.wakeOne();
}

void QtIO::resetInput()
{
    QMutexLocker lock(&inputMutex_);
    cancelled_ = false;
}
