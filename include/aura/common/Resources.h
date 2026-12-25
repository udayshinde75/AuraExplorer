#pragma once

namespace aura {

/// Registers icons, scripts and migrations. They are compiled into a static library, where the linker would
/// otherwise drop them. Called once at the start of main().
void loadResources();

}  // namespace aura
