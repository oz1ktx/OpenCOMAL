#include "settings_dialog.h"
#include "direct_command_panel.h"

#include <qtermwidget.h>

#include <QTabWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QComboBox>
#include <QFontComboBox>
#include <QSpinBox>
#include <QPushButton>
#include <QLineEdit>
#include <QCheckBox>
#include <QFileDialog>
#include <QStandardPaths>
#include <QSettings>
#include <QDir>
#include <QApplication>

namespace {
constexpr const char *kDefaultFontFamily = "Monospace";
constexpr int kDefaultFontSize = 11;
constexpr const char *kCpmDrivePathKey = "CpmDrive/HostPath";
constexpr const char *kFileBrowserFolderKey = "FileBrowser/Folder";
constexpr const char *kCpm3Key = "CpmDrive/ReportCpm3";
constexpr const char *kColorSchemeKey = "OutputPanel/ColorScheme";

void selectColorScheme(QComboBox *combo, const QString &name)
{
    int index = combo->findText(name);
    if (index < 0)
        index = combo->findText(DirectCommandPanel::defaultColorScheme());
    combo->setCurrentIndex(index);
}
}

SettingsDialog::SettingsDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Settings"));
    setModal(true);
    resize(560, 340);

    createWidgets();
    connectSignals();
    loadSettings();
}

void SettingsDialog::createWidgets()
{
    auto *mainLayout = new QVBoxLayout(this);
    auto *tabs = new QTabWidget(this);
    mainLayout->addWidget(tabs);

    // A page for the IDE in general, one for its look, then one per language
    // backend that has settings of its own (only CP/M so far).
    auto *generalPage = new QWidget(tabs);
    auto *generalPageLayout = new QVBoxLayout(generalPage);
    tabs->addTab(generalPage, tr("General"));

    auto *filesGroup = new QGroupBox(tr("Files Panel"), this);
    auto *filesLayout = new QGridLayout(filesGroup);
    filesLayout->addWidget(new QLabel(tr("Start folder:"), this), 0, 0);
    fileBrowserFolderEdit_ = new QLineEdit(this);
    fileBrowserFolderEdit_->setPlaceholderText(tr("Leave empty to use your home folder"));
    browseFileBrowserFolderButton_ = new QPushButton(tr("Browse..."), this);
    filesLayout->addWidget(fileBrowserFolderEdit_, 0, 1);
    filesLayout->addWidget(browseFileBrowserFolderButton_, 0, 2);
    generalPageLayout->addWidget(filesGroup);
    generalPageLayout->addStretch();

    auto *appearancePage = new QWidget(tabs);
    auto *appearanceLayout = new QVBoxLayout(appearancePage);
    tabs->addTab(appearancePage, tr("Fonts && Colours"));

    // ── Editor Font Group ────────────────────────────────────────────
    auto *editorGroup = new QGroupBox(tr("Editor Font"), this);
    auto *editorLayout = new QGridLayout(editorGroup);

    auto *editorFontLabel = new QLabel(tr("Font:"), this);
    editorFontCombo_ = new QFontComboBox(this);
    editorLayout->addWidget(editorFontLabel, 0, 0);
    editorLayout->addWidget(editorFontCombo_, 0, 1);

    auto *editorSizeLabel = new QLabel(tr("Size:"), this);
    editorFontSizeSpinBox_ = new QSpinBox(this);
    editorFontSizeSpinBox_->setMinimum(6);
    editorFontSizeSpinBox_->setMaximum(32);
    editorFontSizeSpinBox_->setValue(11);
    editorFontSizeSpinBox_->setSuffix(tr(" pt"));
    editorLayout->addWidget(editorSizeLabel, 1, 0);
    editorLayout->addWidget(editorFontSizeSpinBox_, 1, 1);

    appearanceLayout->addWidget(editorGroup);

    // ── Output Panel Font Group ──────────────────────────────────────
    auto *outputGroup = new QGroupBox(tr("Output Panel"), this);
    auto *outputLayout = new QGridLayout(outputGroup);

    auto *outputFontLabel = new QLabel(tr("Font:"), this);
    outputFontCombo_ = new QFontComboBox(this);
    outputLayout->addWidget(outputFontLabel, 0, 0);
    outputLayout->addWidget(outputFontCombo_, 0, 1);

    auto *outputSizeLabel = new QLabel(tr("Size:"), this);
    outputFontSizeSpinBox_ = new QSpinBox(this);
    outputFontSizeSpinBox_->setMinimum(6);
    outputFontSizeSpinBox_->setMaximum(32);
    outputFontSizeSpinBox_->setValue(11);
    outputFontSizeSpinBox_->setSuffix(tr(" pt"));
    outputLayout->addWidget(outputSizeLabel, 1, 0);
    outputLayout->addWidget(outputFontSizeSpinBox_, 1, 1);

    auto *colorSchemeLabel = new QLabel(tr("Colours:"), this);
    colorSchemeCombo_ = new QComboBox(this);
    QStringList colorSchemes = QTermWidget::availableColorSchemes();
    colorSchemes.sort(Qt::CaseInsensitive);
    colorSchemes.removeDuplicates();
    colorSchemeCombo_->addItems(colorSchemes);
    outputLayout->addWidget(colorSchemeLabel, 2, 0);
    outputLayout->addWidget(colorSchemeCombo_, 2, 1);

    appearanceLayout->addWidget(outputGroup);
    appearanceLayout->addStretch();

    auto *cpmPage = new QWidget(tabs);
    auto *cpmPageLayout = new QVBoxLayout(cpmPage);
    tabs->addTab(cpmPage, tr("CP/M"));

    // ── CP/M drive A: ──
    auto *cpmGroup = new QGroupBox(tr("Drive A:"), this);
    auto *cpmLayout = new QGridLayout(cpmGroup);

    auto *cpmLabel = new QLabel(tr("Host folder:"), this);
    cpmDrivePathEdit_ = new QLineEdit(this);
    cpmDrivePathEdit_->setPlaceholderText(tr("Leave empty to use the program folder"));
    browseCpmDrivePathButton_ = new QPushButton(tr("Browse..."), this);
    cpmLayout->addWidget(cpmLabel, 0, 0);
    cpmLayout->addWidget(cpmDrivePathEdit_, 0, 1);
    cpmLayout->addWidget(browseCpmDrivePathButton_, 0, 2);

    auto *cpmHint = new QLabel(
        tr("CP/M programs and the A> prompt use this folder as drive A:, and its subfolders B to P as drives B: to P:."), this);
    cpmHint->setWordWrap(true);
    cpmLayout->addWidget(cpmHint, 1, 0, 1, 3);

    cpm3CheckBox_ = new QCheckBox(tr("Report CP/M 3.1 instead of 2.2"), this);
    cpm3CheckBox_->setToolTip(
        tr("Programs written for CP/M 3 check the version and refuse to run on CP/M 2.2."));
    cpmLayout->addWidget(cpm3CheckBox_, 2, 0, 1, 3);

    cpmPageLayout->addWidget(cpmGroup);
    cpmPageLayout->addStretch();

    // ── Buttons ──────────────────────────────────────────────────────

    auto *buttonLayout = new QHBoxLayout;
    okButton_ = new QPushButton(tr("OK"), this);
    cancelButton_ = new QPushButton(tr("Cancel"), this);
    applyButton_ = new QPushButton(tr("Apply"), this);
    resetDefaultsButton_ = new QPushButton(tr("Reset Defaults"), this);

    buttonLayout->addStretch();
    buttonLayout->addWidget(resetDefaultsButton_);
    buttonLayout->addWidget(applyButton_);
    buttonLayout->addWidget(okButton_);
    buttonLayout->addWidget(cancelButton_);

    mainLayout->addLayout(buttonLayout);
}

void SettingsDialog::connectSignals()
{
    connect(okButton_, &QPushButton::clicked, this, &SettingsDialog::onOkClicked);
    connect(cancelButton_, &QPushButton::clicked, this, &SettingsDialog::onCancelClicked);
    connect(applyButton_, &QPushButton::clicked, this, &SettingsDialog::onApply);
    connect(resetDefaultsButton_, &QPushButton::clicked, this, &SettingsDialog::onResetDefaultsClicked);
    connect(browseCpmDrivePathButton_, &QPushButton::clicked, this, &SettingsDialog::onBrowseCpmDrivePath);
    connect(browseFileBrowserFolderButton_, &QPushButton::clicked, this, &SettingsDialog::onBrowseFileBrowserFolder);
}

void SettingsDialog::loadSettings()
{
    // QSettings respects XDG_CONFIG_HOME by default
    // If XDG_CONFIG_HOME is not set, defaults to ~/.config
    QSettings settings("OpenCOMAL", "IDE");

    // Load editor font settings
    QString editorFontFamily = settings.value("EditorFont/Family", kDefaultFontFamily).toString();
    int editorFontSize = settings.value("EditorFont/Size", kDefaultFontSize).toInt();

    editorFontCombo_->setCurrentFont(QFont(editorFontFamily));
    editorFontSizeSpinBox_->setValue(editorFontSize);

    // Load output font settings
    QString outputFontFamily = settings.value("OutputFont/Family", kDefaultFontFamily).toString();
    int outputFontSize = settings.value("OutputFont/Size", kDefaultFontSize).toInt();

    outputFontCombo_->setCurrentFont(QFont(outputFontFamily));
    outputFontSizeSpinBox_->setValue(outputFontSize);

    selectColorScheme(colorSchemeCombo_, settings.value(kColorSchemeKey).toString());

    fileBrowserFolderEdit_->setText(settings.value(kFileBrowserFolderKey, QString()).toString());
    cpmDrivePathEdit_->setText(settings.value(kCpmDrivePathKey, QString()).toString());
    cpm3CheckBox_->setChecked(settings.value(kCpm3Key, false).toBool());
}

void SettingsDialog::saveSettings()
{
    QSettings settings("OpenCOMAL", "IDE");

    // Save editor font settings
    settings.setValue("EditorFont/Family", editorFontCombo_->currentFont().family());
    settings.setValue("EditorFont/Size", editorFontSizeSpinBox_->value());

    // Save output font settings
    settings.setValue("OutputFont/Family", outputFontCombo_->currentFont().family());
    settings.setValue("OutputFont/Size", outputFontSizeSpinBox_->value());
    settings.setValue(kColorSchemeKey, colorSchemeCombo_->currentText());
    settings.setValue(kFileBrowserFolderKey, fileBrowserFolderEdit_->text().trimmed());
    settings.setValue(kCpmDrivePathKey, cpmDrivePathEdit_->text().trimmed());
    settings.setValue(kCpm3Key, cpm3CheckBox_->isChecked());

    settings.sync();
}

void SettingsDialog::onApply()
{
    saveSettings();
    editorFont_ = QFont(editorFontCombo_->currentFont().family(), editorFontSizeSpinBox_->value());
    outputFont_ = QFont(outputFontCombo_->currentFont().family(), outputFontSizeSpinBox_->value());
    emit fontsApplied(editorFont_, outputFont_);
    emit colorSchemeApplied(colorSchemeCombo_->currentText());
    emit fileBrowserFolderApplied(fileBrowserFolder());
}

void SettingsDialog::onOkClicked()
{
    onApply();
    accept();
}

void SettingsDialog::onCancelClicked()
{
    reject();
}

void SettingsDialog::onResetDefaultsClicked()
{
    editorFontCombo_->setCurrentFont(QFont(kDefaultFontFamily));
    editorFontSizeSpinBox_->setValue(kDefaultFontSize);
    outputFontCombo_->setCurrentFont(QFont(kDefaultFontFamily));
    outputFontSizeSpinBox_->setValue(kDefaultFontSize);
    selectColorScheme(colorSchemeCombo_, DirectCommandPanel::defaultColorScheme());
    fileBrowserFolderEdit_->clear();
    cpmDrivePathEdit_->clear();
    cpm3CheckBox_->setChecked(false);

    // Apply immediately so users can preview defaults without closing the dialog.
    onApply();
}

void SettingsDialog::onBrowseCpmDrivePath()
{
    const QString startDir = cpmDrivePathEdit_->text().trimmed().isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::HomeLocation)
        : cpmDrivePathEdit_->text().trimmed();
    const QString folder = QFileDialog::getExistingDirectory(
        this, tr("Select CP/M Drive Folder"), startDir,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (!folder.isEmpty()) {
        cpmDrivePathEdit_->setText(folder);
    }
}

void SettingsDialog::onBrowseFileBrowserFolder()
{
    const QString current = fileBrowserFolderEdit_->text().trimmed();
    const QString folder = QFileDialog::getExistingDirectory(
        this, tr("Select Start Folder for the Files Panel"),
        current.isEmpty() ? QDir::homePath() : current, QFileDialog::ShowDirsOnly);
    if (!folder.isEmpty()) {
        fileBrowserFolderEdit_->setText(folder);
    }
}

QString SettingsDialog::fileBrowserFolder()
{
    QSettings settings("OpenCOMAL", "IDE");
    const QString folder = settings.value(kFileBrowserFolderKey, QString()).toString().trimmed();
    return !folder.isEmpty() && QDir(folder).exists() ? folder : QDir::homePath();
}

QFont SettingsDialog::editorFont() const
{
    return editorFont_;
}

QFont SettingsDialog::outputFont() const
{
    return outputFont_;
}

QString SettingsDialog::cpmDrivePath() const
{
    return cpmDrivePathEdit_->text().trimmed();
}
