#include "language_backend.h"

#include "comal_backend.h"
#include "z80_backend.h"

std::unique_ptr<ILanguageBackend> BackendFactory::createBackend(LanguageId language)
{
    switch (language) {
    case LanguageId::Comal:
        return std::make_unique<ComalBackend>();
    case LanguageId::Z80Assembly:
        return std::make_unique<Z80Backend>();
    default:
        return nullptr;
    }
}
