#pragma once

// INTERNAL to src/vst -- the native window that shows a plugin's own editor.
// Use Vst3Plugin::openEditor / closeEditor / toggleEditor from outside.

#include <memory>
#include <string>

namespace Steinberg::Vst {
class IEditController;
}

namespace hem::vst::detail {

class EditorWindow {
public:
    // Detaches the plugin's view and destroys the window if still open.
    virtual ~EditorWindow() = default;
    // False once the user has closed the window with its [X] button.
    virtual bool isOpen() const noexcept = 0;
};

// True where a native editor window can be shown (Windows).
bool editorWindowsSupported() noexcept;

// Create and show the plugin's editor in a top-level window titled `title`.
// Must be called on the UI thread; the window's messages are delivered by
// that thread's message loop. Returns null and fills `error` on failure.
std::unique_ptr<EditorWindow> openEditorWindow(Steinberg::Vst::IEditController* controller,
                                               const std::string&               title,
                                               std::string&                     error);

} // namespace hem::vst::detail
