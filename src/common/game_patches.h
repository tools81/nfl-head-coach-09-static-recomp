#pragma once

#include <filesystem>

// Xenia game patches (.patch.toml files in the patches folder, in Xenia's format).
//
// The game's code is recompiled ahead of time, so a patch cannot change it while the game runs: XenonRecomp
// applies the enabled patches to the image when it recompiles the game (config game_patches_directory_path),
// so their code is part of the build, and lists the bytes they change in ppc/ppc_game_patches.cpp. The game
// writes those into its image at startup, as Xenia does, which also gives the patches' data. Changing the
// patch files takes effect when the game is recompiled and rebuilt; the game notices when they have changed
// since (GamePatchFilesChanged) and offers to.

namespace hc09
{
    // Writes the recompiled patches' bytes into the loaded image and logs their names.
    void ApplyGamePatches();

    // True when the patch files in <projectFolder>/patches are not the ones the game was built with (one was
    // added, removed or edited): the fingerprint XenonRecomp took of them differs from theirs now.
    bool GamePatchFilesChanged(const std::filesystem::path& projectFolder);
}
