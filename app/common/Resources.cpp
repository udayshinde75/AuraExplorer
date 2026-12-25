#include "aura/common/Resources.h"

#include <QDir>

// Q_INIT_RESOURCE does not work inside a namespace.
static void initialize() {
    Q_INIT_RESOURCE(aura);
}

namespace aura {

void loadResources() {
    initialize();
}

}  // namespace aura
