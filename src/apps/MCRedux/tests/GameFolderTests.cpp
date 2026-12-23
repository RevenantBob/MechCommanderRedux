#include "stdafx.h"
#include "../MCGameFolder.h"
#include "MCTest.h"
#include "platform/MCUtf8Path.h"

namespace
{
    /// <summary>A scratch folder of the test's own under the temp folder, deleted with it.</summary>
    class ScratchFolder
    {
    public:
        explicit ScratchFolder(std::string_view name)
            : _Path(std::filesystem::temp_directory_path() / "mc_game_folder_tests" / name)
        {
            std::error_code error;
            std::filesystem::remove_all(_Path, error);
            std::filesystem::create_directories(_Path);
        }

        ~ScratchFolder()
        {
            std::error_code error;
            std::filesystem::remove_all(_Path, error);
        }

        const std::filesystem::path& Path() const { return _Path; }

    private:
        std::filesystem::path _Path;
    };

    /// <summary>Makes <paramref name="folder"/> look like an install: its SYSTEM.CFG and, unless not, MCX.EXE.</summary>
    std::filesystem::path MakeInstall(const std::filesystem::path& folder, bool withExe = true,
                                      std::string_view config = "SYSTEM.CFG", std::string_view exe = "MCX.EXE")
    {
        std::filesystem::create_directories(folder);
        std::ofstream(folder / config) << "FITini\n";

        if (withExe)
        {
            std::ofstream(folder / exe) << "MZ";
        }

        return folder;
    }
}

/// <summary>
/// The search finds installs (SYSTEM.CFG beside MCX.EXE, in any case) in a folder, its subfolders, and the C: drive of
/// a Wine wrapper; not mods inside an install, Windows' or the user profiles' folders, other apps, folders past the
/// depth, or folders reached through a link.
/// </summary>
TEST_CASE("launcher: the game is found in folders and Wine wrappers, not in mods, profiles or links")
{
    const ScratchFolder scratch("search");
    const std::filesystem::path& root = scratch.Path();
    const std::filesystem::path wrapperDrive = root / "MechCommander Gold.app" / "Contents" / "Resources" / "drive_c";
    const std::filesystem::path wrapped = MakeInstall(wrapperDrive / "Program Files" / "MicroProse" / "MCX");
    MakeInstall(wrapped / "MCG Darkest Hours");
    MakeInstall(wrapperDrive / "windows" / "MCX");
    MakeInstall(wrapperDrive / "users" / "player" / "Desktop" / "MCX");
    const std::filesystem::path kegworks = MakeInstall(root / "Games" / "Kegworks.app" / "Contents" / "SharedSupport" /
                                                       "prefix" / "drive_c" / "GOG Games" / "MechCommander Gold");
    MakeInstall(root / "Other.app" / "Game");
    const std::filesystem::path lowercase = MakeInstall(root / "Games" / "MCG", true, "system.cfg", "mcx.exe");
    MakeInstall(root / "No Exe", false);
    MakeInstall(root / "Deep" / "er" / "MCX");

    std::error_code linkError;
    std::filesystem::create_directory_symlink(root / "Games", root / "Link", linkError);

    const std::vector<std::filesystem::path> found = MCGameFolder::FindInstalls(root, 2);
    std::vector<std::filesystem::path> expected = {kegworks, lowercase, wrapped};
    std::ranges::sort(expected);
    REQUIRE_EQ(found.size(), expected.size());

    for (size_t i = 0; i < found.size(); i++)
    {
        CHECK_EQ(MCFileSystem::ToUtf8(found[i]), MCFileSystem::ToUtf8(expected[i]));
    }

    // A wrapper itself, as the player might choose it.
    const std::vector<std::filesystem::path> inWrapper = MCGameFolder::FindInstalls(root / "MechCommander Gold.app", 0);
    REQUIRE_EQ(inWrapper.size(), size_t{1});
    CHECK_EQ(MCFileSystem::ToUtf8(inWrapper.front()), MCFileSystem::ToUtf8(wrapped));

    CHECK(MCGameFolder::HasGameData(lowercase));
    CHECK(MCGameFolder::HasGameData(root / "No Exe"));
    CHECK(!MCGameFolder::IsInstall(root / "No Exe"));
    CHECK(!MCGameFolder::HasGameData(root / "Missing"));
}

#if defined(__linux__)
/// <summary>
/// On Linux the search of a home folder finds installs in ~/Games and in the Wine prefixes there, in ~/.wine and in
/// Steam's Proton prefixes, those once though ~/.steam/steam links to the same folder; not in other folders.
/// </summary>
TEST_CASE("launcher: on Linux the game is found in ~/Games, Wine prefixes and Proton's")
{
    const ScratchFolder scratch("home");
    const std::filesystem::path& home = scratch.Path();
    const std::filesystem::path installed = std::filesystem::path("drive_c") / "Program Files" / "MicroProse" / "MCX";
    const std::filesystem::path steam = home / ".local/share/Steam";
    CHECK(MCGameFolder::FindInHome(home).empty());

    std::vector<std::filesystem::path> expected = {
        MakeInstall(home / "Games" / "MechCommander Gold", true, "system.cfg", "mcx.exe"),
        MakeInstall(home / "Games" / "mechcommander-lutris" / installed),
        MakeInstall(home / "Games/Heroic/Prefixes/default/MCG/pfx" / installed),
        MakeInstall(home / ".wine" / installed),
        MakeInstall(home / ".local/share/bottles/bottles/MCG" / installed),
        MakeInstall(steam / "steamapps/compatdata/2147483649/pfx" / installed),
    };

    MakeInstall(home / "Documents" / "MCX");
    MakeInstall(home / ".wine/drive_c/users/player/MCX");
    MakeInstall(steam / "steamapps/compatdata/1/pfx/drive_c/windows/MCX");
    std::filesystem::create_directories(home / ".steam");
    std::filesystem::create_directory_symlink(steam, home / ".steam" / "steam");

    std::vector<std::filesystem::path> found;

    // Through the link or not, the same folders.
    for (const std::filesystem::path& install : MCGameFolder::FindInHome(home))
    {
        found.push_back(std::filesystem::canonical(install));
    }

    for (std::filesystem::path& install : expected)
    {
        install = std::filesystem::canonical(install);
    }

    std::ranges::sort(found);
    std::ranges::sort(expected);
    REQUIRE_EQ(found.size(), expected.size());

    for (size_t i = 0; i < found.size(); i++)
    {
        CHECK_EQ(MCFileSystem::ToUtf8(found[i]), MCFileSystem::ToUtf8(expected[i]));
    }
}

/// <summary>
/// On Linux the games set up in Lutris are followed to their program's folder and their Wine prefix, outside ~/Games
/// too, however Lutris spells the paths: broken over lines, quoted, escaped, or relative to the prefix. Only the
/// "game" section counts, and files that can't be read are passed over.
/// </summary>
TEST_CASE("launcher: on Linux the game is found where Lutris's games are")
{
    const ScratchFolder scratch("lutris");
    const std::filesystem::path home = scratch.Path() / "home";
    const std::filesystem::path other = scratch.Path() / "other disk";
    const std::string root = MCFileSystem::ToUtf8(other);
    const std::filesystem::path installed = std::filesystem::path("drive_c") / "Program Files" / "MicroProse" / "MCX";
    const std::filesystem::path games = home / ".config/lutris/games";

    const auto write = [](const std::filesystem::path& file, std::string_view text)
    {
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    };

    std::vector<std::filesystem::path> expected = {
        MakeInstall(other / "Mod"),
        MakeInstall(other / "prefix" / installed),
        MakeInstall(other / "beside" / "MCG"),
        MakeInstall(other / "a long name" / "MCX"),
        MakeInstall(other / "it's: #1"),
        MakeInstall(other / std::filesystem::path(u8"\u0141\u00F3d\u017A mecha")),
        MakeInstall(other / "relative" / "Deep/er/than/a/drive/is/searched"),
        MakeInstall(home / "Own"),
        MakeInstall(other / "data"),
        MakeInstall(other / "flatpak"),
    };

    // The program needn't be MCX.EXE; the installer's own "game" and "prefix", further in, don't count.
    write(games / "mod.yml", "game:\n  exe: " + root + "/Mod/MCX1440x900.EXE\n  prefix: " + root +
                                 "/prefix\ngame_slug: mcg\nscript:\n  game:\n    exe: " + root +
                                 "/Unnamed/MCX.EXE\n  prefix: " + root + "/Unnamed\n");
    write(games / "beside.yml", "game:\r\n  args: ''\r\n  exe: " + root + "/beside/launcher.exe\r\n");
    write(games / "folded.yml", "game:\n  exe: " + root + "/a long\n    name/MCX/MCX.EXE\n");
    write(games / "single.yml", "game:\n  exe: '" + root + "/it''s:\n    #1/MCX.EXE'\n");
    write(games / "double.yml", "game:\n  exe: \"" + root + "/\\u0141\\xF3d\\u017A\\\n    \\ mecha/MCX.EXE\"\n");
    write(games / "relative.yml",
          "game:\n  exe: Deep/er/than/a/drive/is/searched/MCX.EXE\n  prefix: " + root + "/relative\n");
    write(games / "home.yml", "game:\n  exe: ~/Own/MCX.EXE\n");
    write(home / ".local/share/lutris/games/data.yml", "game:\n  exe: " + root + "/data/MCX.EXE\n");
    write(home / ".var/app/net.lutris.Lutris/config/lutris/games/flatpak.yml",
          "game:\n  exe: " + root + "/flatpak/MCX.EXE\n");

    MakeInstall(other / "Unnamed");
    write(games / "notes.txt", "game:\n  exe: " + root + "/Unnamed/MCX.EXE\n");
    write(games / "empty.yml", "");
    write(games / "binary.yml", std::string_view("\0\xFF\n:\n  \0", 8));
    write(games / "novalue.yml", "game:\n  exe:\n  prefix\n");
    write(games / "open.yml", "game:\n  exe: \"" + root + "/Unnamed/MCX.EXE\n  prefix: '" + root + "/Unnamed");
    write(games / "escape.yml", "game:\n  exe: \"" + root + "/Unnamed/\\u01\"\n  prefix: \"\\");
    write(games / "missing.yml", "game:\n  exe: " + root + "/Gone/MCX.EXE\n  prefix: " + root + "/Gone\n");
    std::filesystem::create_directories(games / "folder.yml");
    std::filesystem::create_symlink(games / "nowhere", games / "link.yml");

    std::vector<std::filesystem::path> found = MCGameFolder::FindInHome(home);
    std::ranges::sort(found);
    std::ranges::sort(expected);
    REQUIRE_EQ(found.size(), expected.size());

    for (size_t i = 0; i < found.size(); i++)
    {
        CHECK_EQ(MCFileSystem::ToUtf8(found[i]), MCFileSystem::ToUtf8(expected[i]));
    }
}

/// <summary>On Linux MCREDUX_CHOOSE_FOLDER asks for the game's folder again, unless it is empty.</summary>
TEST_CASE("launcher: on Linux an environment variable asks for the game folder again")
{
    constexpr const char* Variable = "MCREDUX_CHOOSE_FOLDER";
    SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), Variable);
    CHECK(!MCGameFolder::ChoiceRequested());
    SDL_SetEnvironmentVariable(SDL_GetEnvironment(), Variable, "", true);
    CHECK(!MCGameFolder::ChoiceRequested());
    SDL_SetEnvironmentVariable(SDL_GetEnvironment(), Variable, "1", true);
    CHECK(MCGameFolder::ChoiceRequested());
    SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), Variable);
}

/// <summary>
/// In an AppImage MCRedux's folder is the AppImage's, not the one it is mounted on. Another program's AppImage, whose
/// variables MCRedux inherits when started from it, doesn't count.
/// </summary>
TEST_CASE("launcher: in an AppImage the program's folder is the AppImage's")
{
    const ScratchFolder scratch("appimage");
    SDL_Environment* environment = SDL_GetEnvironment();
    const std::filesystem::path own = MCFileSystem::FromUtf8(SDL_GetBasePath());
    const std::string appImage = MCFileSystem::ToUtf8(scratch.Path() / "MechCommanderRedux.AppImage");

    SDL_UnsetEnvironmentVariable(environment, "APPDIR");
    SDL_UnsetEnvironmentVariable(environment, "APPIMAGE");
    CHECK(MCGameFolder::ProgramFolder() == own);

    SDL_SetEnvironmentVariable(environment, "APPIMAGE", appImage.c_str(), true);
    CHECK(MCGameFolder::ProgramFolder() == own);
    SDL_SetEnvironmentVariable(environment, "APPDIR", MCFileSystem::ToUtf8(scratch.Path()).c_str(), true);
    CHECK(MCGameFolder::ProgramFolder() == own);
    SDL_SetEnvironmentVariable(environment, "APPDIR", SDL_GetBasePath(), true);
    CHECK(MCGameFolder::ProgramFolder() == scratch.Path());

    SDL_UnsetEnvironmentVariable(environment, "APPDIR");
    SDL_UnsetEnvironmentVariable(environment, "APPIMAGE");
}
#endif

/// <summary>The chosen folder is remembered in the user folder, accented letters and all; none is empty.</summary>
TEST_CASE("launcher: the chosen game folder is remembered for the next start")
{
    const ScratchFolder scratch("remember");
    const std::filesystem::path user = scratch.Path() / "user";
    CHECK(MCGameFolder::Remembered(user).empty());

    const std::filesystem::path game = scratch.Path() / std::filesystem::path(u8"Jeux vidéo") / "MechCommander Gold";
    CHECK(MCGameFolder::Remember(user, game).empty());
    CHECK(MCGameFolder::Remembered(user) == game);

    const std::filesystem::path other = scratch.Path() / "MCG";
    CHECK(MCGameFolder::Remember(user, other).empty());
    CHECK(MCGameFolder::Remembered(user) == other);
}

/// <summary>Copies are named by their Wine wrapper, their CrossOver bottle, or else their folder.</summary>
TEST_CASE("launcher: copies of the game are told apart by wrapper, bottle or folder")
{
    const std::filesystem::path install = std::filesystem::path("Program Files") / "MicroProse" / "MCX";
    CHECK_EQ(MCGameFolder::Label(std::filesystem::path("Applications") / "MechCommander Gold.app" / "Contents" /
                                 "Resources" / "drive_c" / install),
             std::string("MechCommander Gold.app"));
    CHECK_EQ(MCGameFolder::Label(std::filesystem::path("Library") / "Application Support" / "CrossOver" / "Bottles" /
                                 "MCG" / "drive_c" / install),
             std::string("MCG bottle"));
    CHECK_EQ(MCGameFolder::Label(std::filesystem::path("Games") / "MechCommander Gold"),
             std::string("MechCommander Gold"));
}
