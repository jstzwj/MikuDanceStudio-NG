#pragma once
// Native input-routing probe for the Velvet takeover (P0-12).
//
// The viewport is a native QWindow container and every HUD layer is a native
// sibling, so Qt-level event tests cannot prove where a real click lands. This
// probe asks Windows where the click would go, then posts real mouse messages
// to that window and checks the editor state it produced.
#include <QString>

namespace mikudancestudio::qt {
class EditorWindow;
// Shows the window, writes <base>.json and <base>.png, then quits the app.
// Returns false when the platform has no native window handles.
bool RunVelvetProbe(EditorWindow& window, const QString& basePath);
} // namespace mikudancestudio::qt
