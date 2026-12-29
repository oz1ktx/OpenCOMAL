#pragma once

#include <QString>
#include <QStringList>

enum class LanguageId {
    Comal,
    Z80Assembly,
};

/// What the IDE shows and passes on for one language. The main window asks
/// this instead of checking the language or the file extension itself.
struct LanguageProfile {
    LanguageId id;
    QString name;
    QStringList sourceExtensions;    ///< edited, and built first if buildStep (".asm")
    QStringList programExtensions;   ///< run as they are (".com")
    bool buildStep;                  ///< Assemble and Rebuild actions, Assembly Output dock
    bool usesCpmSettings;            ///< runs get the CP/M drive folder and CP/M 3 setting
    bool keywordHelp;                ///< Help panel follows the keyword under the cursor; LSP hover
};

inline const LanguageProfile &languageProfile(LanguageId language)
{
    static const LanguageProfile comal{
        LanguageId::Comal, QStringLiteral("COMAL"),
        {".lst", ".cml", ".comal", ".prl", ".prc"}, {},
        false, false, true,
    };
    static const LanguageProfile z80{
        LanguageId::Z80Assembly, QStringLiteral("Z80 Assembly"),
        {".asm", ".z80", ".s"}, {".com"},
        true, true, false,
    };
    return language == LanguageId::Z80Assembly ? z80 : comal;
}

namespace language_detail {
inline bool endsWithAny(const QString &path, const QStringList &extensions)
{
    for (const QString &ext : extensions) {
        if (path.endsWith(ext, Qt::CaseInsensitive))
            return true;
    }
    return false;
}
} // namespace language_detail

/// The language of a file, by its extension. Anything unknown is COMAL.
inline LanguageId detectLanguageFromFilePath(const QString &filePath)
{
    const LanguageProfile &z80 = languageProfile(LanguageId::Z80Assembly);
    if (language_detail::endsWithAny(filePath, z80.sourceExtensions)
        || language_detail::endsWithAny(filePath, z80.programExtensions))
        return LanguageId::Z80Assembly;
    return LanguageId::Comal;
}

/// True for a source file that is built before it runs (assembly, not .COM).
inline bool needsBuild(const QString &filePath)
{
    const LanguageProfile &profile = languageProfile(detectLanguageFromFilePath(filePath));
    return profile.buildStep && language_detail::endsWithAny(filePath, profile.sourceExtensions);
}

inline bool isComalLanguage(LanguageId language)
{
    return language == LanguageId::Comal;
}
