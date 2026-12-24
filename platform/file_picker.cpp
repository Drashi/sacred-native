#include "file_picker.h"
#include <cstdio>
#include <sys/wait.h>

namespace sacred {
namespace {
struct Reply {
    int status;
    std::string text;
};
Reply dialog(const std::vector<std::string>& arguments) {
    std::string command;
    for (const auto& argument : arguments) {
        command += " '";
        for (char ch : argument) {
            command += ch == '\'' ? "'\\''" : std::string(1, ch);
        }

        command += "'";
    }

    FILE* pipe = popen((command + " 2>/dev/null").c_str(), "r");
    if (!pipe) {
        return {-1, {}};
    }

    std::string text;
    char buffer[4096];
    while (fgets(buffer, sizeof buffer, pipe)) {
        text += buffer;
    }

    const int status = pclose(pipe);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
        text.pop_back();
    }

    return {status >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1, text};
}
}

FilePickerResult pick_file(const FilePickerRequest& request) {
    const auto filter = "*." + request.extension;
    const auto initial = request.directory.empty() ? "" : request.directory.string() + "/";
    auto file = dialog(
        {"zenity", "--file-selection", "--title=" + request.title, "--filename=" + initial, "--file-filter=" + filter});
    const bool kde = file.status == 127;
    if (kde) {
        file = dialog({"kdialog", "--title", request.title, "--getopenfilename", initial, filter});
    }

    if (file.status == 127 || file.status == -1) {
        return {{}, {}, "The system file chooser is unavailable. Install zenity or kdialog and try again."};
    }

    if (file.status != 0 || file.text.empty()) {
        return {};
    }

    FilePickerResult result{file.text, {}, {}};
    if (request.choices.empty()) {
        return result;
    }

    std::vector<std::string> arguments;
    if (kde) {
        arguments = {"kdialog", "--title", request.title, "--combobox", request.choice_label};
        for (const auto& choice : request.choices) {
            arguments.push_back(choice.second);
        }
    } else {
        arguments = {"zenity",
                     "--list",
                     "--title=" + request.title,
                     "--text=" + request.choice_label,
                     "--column=" + request.choice_label,
                     "--column=Code",
                     "--hide-column=2",
                     "--print-column=2"};
        for (const auto& choice : request.choices) {
            arguments.push_back(choice.second);
            arguments.push_back(choice.first);
        }
    }

    arguments.push_back("Other...");
    if (!kde) {
        arguments.push_back("__custom__");
    }

    const auto choice = dialog(arguments);
    if (choice.status != 0 || choice.text.empty()) {
        return {};
    }

    if (choice.text == (kde ? "Other..." : "__custom__")) {
        const auto custom =
            kde ? dialog({"kdialog", "--title", request.title, "--inputbox", "Language code, e.g. PT-BR"})
                : dialog({"zenity", "--entry", "--title=" + request.title, "--text=Language code, e.g. PT-BR"});
        if (custom.status != 0) {
            return {};
        }

        result.choice = custom.text;
    } else if (kde) {
        for (const auto& item : request.choices) {
            if (item.second == choice.text) {
                result.choice = item.first;
            }
        }
    } else {
        result.choice = choice.text;
    }

    return result;
}
}
