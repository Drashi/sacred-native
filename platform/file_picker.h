#pragma once
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace sacred {
struct FilePickerRequest {
    std::string title, extension, choice_label;
    std::filesystem::path directory;
    std::vector<std::pair<std::string, std::string>> choices; // value, displayed name
};
struct FilePickerResult {
    std::filesystem::path file;
    std::string choice, error;
};
// A system file chooser, optionally with a named choice and an "Other" text value. Empty file/error means Cancel.
// Call on the UI thread; the dialog owns navigation, keyboard input and file selection.
FilePickerResult pick_file(const FilePickerRequest& request);
}
