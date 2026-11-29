#pragma once

// Enough of a window for logName: the app id is m_initialClass, and get()
// is only the address appended after it. Hyprland's CSharedPointer::get
// (hyprutils SharedPtr.hpp) likewise returns the object pointer and does
// not modify the string.

#include <memory>
#include <string>

struct CWindowStub {
    std::string m_initialClass;
};

using PHLWINDOW = std::shared_ptr<CWindowStub>;
