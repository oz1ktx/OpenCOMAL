#pragma once
#include <QDialog>
#include <QFont>
#include <QString>

class QComboBox;
class QFontComboBox;
class QSpinBox;
class QPushButton;
class QLineEdit;
class QCheckBox;

// Settings dialog for configuring editor/output fonts and sizes.
// Uses QSettings with XDG_CONFIG_HOME support.
class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit SettingsDialog(QWidget *parent = nullptr);

    QFont editorFont() const;
    QFont outputFont() const;
    QString cpmDrivePath() const;
    /// The Files panel's folder from the settings (the home folder when none is set).
    static QString fileBrowserFolder();

signals:
    void fontsApplied(const QFont &editorFont, const QFont &outputFont);
    void colorSchemeApplied(const QString &name);
    void fileBrowserFolderApplied(const QString &folder);

private slots:
    void onApply();
    void onOkClicked();
    void onCancelClicked();
    void onResetDefaultsClicked();
    void onBrowseCpmDrivePath();
    void onBrowseFileBrowserFolder();
    void loadSettings();
    void saveSettings();

private:
    void createWidgets();
    void connectSignals();

    // Editor font settings
    QFontComboBox *editorFontCombo_;
    QSpinBox      *editorFontSizeSpinBox_;
    QFont         editorFont_;

    // Output font settings
    QFontComboBox *outputFontCombo_;
    QSpinBox      *outputFontSizeSpinBox_;
    QFont         outputFont_;
    QComboBox     *colorSchemeCombo_;

    // Files panel
    QLineEdit     *fileBrowserFolderEdit_;
    QPushButton   *browseFileBrowserFolderButton_;

    // CP/M drive mapping
    QLineEdit     *cpmDrivePathEdit_;
    QPushButton   *browseCpmDrivePathButton_;
    QCheckBox     *cpm3CheckBox_;

    // Buttons
    QPushButton *okButton_;
    QPushButton *cancelButton_;
    QPushButton *applyButton_;
    QPushButton *resetDefaultsButton_;
};
