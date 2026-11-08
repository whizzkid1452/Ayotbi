#include <ayotbi/BuildInfo.h>

#include <iostream>
#include <string_view>

int main(int argc, char* argv[])
{
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        std::cout << "Ayotbi " << ayotbi::build::version << '\n';
        return 0;
    }

    if (argc != 1) {
        std::cerr << "Usage: ayotbi-build-info [--version]\n";
        return 2;
    }

    std::cout << "{\n"
              << "  \"application\": \"Ayotbi\",\n"
              << "  \"version\": \"" << ayotbi::build::version << "\",\n"
              << "  \"cppStandard\": 20,\n"
              << "  \"juceRevision\": \"" << ayotbi::build::juceRevision << "\",\n"
              << "  \"tracktionRevision\": \"" << ayotbi::build::tracktionRevision << "\",\n"
              << "  \"tracktionPatchSha256\": \"" << ayotbi::build::tracktionPatchSha256 << "\",\n"
              << "  \"sqliteVersion\": \"" << ayotbi::build::sqliteVersion << "\",\n"
              << "  \"sqliteArchiveSha256\": \"" << ayotbi::build::sqliteArchiveSha256 << "\"\n"
              << "}\n";
}
