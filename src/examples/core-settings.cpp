#include <musikcore/settings.hpp>

#include <iostream>

namespace api = musik::core::api;

int main(int argc, char** argv) {
    if (argc > 2) {
        std::cerr << "Usage: settings_cpp [music-directory]\n";
        return 1;
    }

    try {
        /* opening the same named store on the next run brings back this app's saved values. */
        api::Settings settings("music-browser-example");
        const auto previous = settings.GetString("music_directory");

        if (previous.empty()) {
            std::cout << "No music directory saved yet.\n";
        }
        else {
            std::cout << "Saved music directory: " << previous << '\n';
        }

        if (argc == 2) {
            /* `SetString()` changes the in-memory value. `Save()` writes it to disk. */
            settings.SetString("music_directory", argv[1]);

            const auto status = settings.Save();

            if (status != MC_OK) {
                throw api::Error(status);
            }

            std::cout << "Saved " << argv[1] << '\n';
        }

        return 0;
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
