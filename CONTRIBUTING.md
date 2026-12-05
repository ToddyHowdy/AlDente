# Contributing

The main thing I want to focus on right now is getting the base game rendering properly and making it playable through a single window. The fancy graphics stuff can come later. If you have an idea for a fairly large change, open an issue first. See [LICENSE](LICENSE) for the license.

## Testing

The full build is covered in the [installation guide](docs/installation.md). If you only want to test the non-rendering code, you don't need the game or Vulkan. You do need a C++20 compiler, CMake and Python with Tk for the launcher tests.

```sh
python -m venv .venv
.venv/bin/python -m pip install numpy
cmake -S . -B build-headless -DALDENTE_BUILD_VIEWER=OFF -DCMAKE_BUILD_TYPE=Debug -DPython3_EXECUTABLE="$PWD/.venv/bin/python"
cmake --build build-headless --parallel
ctest --test-dir build-headless --output-on-failure
.venv/bin/python tests/run_python_tests.py build-headless/aldente-inspect
```

The [Linux workflow](.github/workflows/linux.yml) builds the native viewer and shaders and runs the C++ and Python tests using synthetic data. It can't build the bridge without the game's assemblies or test the actual game. Build the bridge locally and test with both windows visible before trying F4/F5.

## A few things to keep in mind

- Keep the code human readable. Give things sensible names and comment anything that isn't obvious.
- Try not to break older capture formats or protocols. If something needs to change, document how to migrate it.
- Add regression tests when changing the protocols, parsers or asset recovery.
- Keep Linux-specific code separate where possible. I would like a Windows port to be an option later.
- Don't commit extracted game assets, exports, caches, build output, logs, personal paths or screenshots with private info.
- Keep unrelated changes separate and be clear about what you actually tested in-game.

## Bugs

Let me know which version/commit you're using, your distro, GPU and driver, Proton and BepInEx versions, the track and race mode. Include what you did, what you expected to happen and what actually happened. If you were using F4/F5/F6, mention that too.

The viewer title and relevant log lines are particularly useful. Remove personal info (usernames, local paths, IPs, etc.) before posting. Please don't upload your entire export folder or asset database.
