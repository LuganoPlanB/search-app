// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include <planb/models.hpp>

#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace planb::llm;

namespace {

const std::string pinned(40, '1');
const std::string moved(40, '2');
const ModelFile weights{"weights.gguf", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"};
const ModelFile config{"config/main.json", 5, "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824"};
const ModelManifest single{"fixtures/test", pinned, {weights}, {}};
const ModelManifest multi{"fixtures/test", pinned, {weights, config}, {}};

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

template<typename Run>
void require_error(ModelErrorCode code, Run run) {
    try {
        run();
    } catch (const ModelError& error) {
        require(error.code() == code, error.what());
        return;
    }
    throw std::runtime_error("Expected a model error.");
}

class Fixture {
public:
    Fixture() {
        std::random_device random;
        const auto temporary = fs::temp_directory_path();
        for (int attempt = 0; attempt < 20; ++attempt) {
            const auto directory = temporary / ("planb-models-" + std::to_string(random()));
            if (fs::create_directory(directory)) {
                root = directory;
                return;
            }
        }
        throw std::runtime_error("Could not allocate a model fixture.");
    }

    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    fs::path root;
};

void write(const fs::path& path, const char* text) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << text;
    file.close();
    require(static_cast<bool>(file), "Could not write a fixture file.");
}

void locations() {
    Fixture fixture;
    const auto home = fixture.root / u8"caf\u00e9";
    const auto local = fixture.root / u8"\u6a21\u578b";
    const auto text = [](const fs::path& path) {
        const auto utf8 = path.u8string();
        return std::string(utf8.begin(), utf8.end());
    };
    std::map<std::string_view, std::string> values{
        {"HF_HUB_CACHE", text(fixture.root / "current")},
        {"HUGGINGFACE_HUB_CACHE", text(fixture.root / "legacy")},
        {"HF_HOME", text(fixture.root / "hf-home")},
#ifdef _WIN32
        {"USERPROFILE", text(home)},
        {"LOCALAPPDATA", text(local)},
#else
        {"HOME", text(home)},
        {"XDG_DATA_HOME", text(local)},
#endif
    };
    const Environment environment = [&](std::string_view name) {
        const auto found = values.find(name);
        return found == values.end() ? std::string{} : found->second;
    };
    auto storage = model_storage({}, environment);
    require(storage.registry == local / "local-ai" / "models", "Wrong default shared registry.");
    require(storage.compiled == local / "local-ai" / "compiled", "Wrong default compiled state.");
    require(storage.hub == fixture.root / "current", "HF_HUB_CACHE lost priority.");
    const auto configured = model_storage({fixture.root / "network-free",
                                           fixture.root / "hub-override",
                                           fixture.root / "accelerator"}, environment);
    require(configured.hub == fixture.root / "hub-override" &&
            configured.registry == fixture.root / "network-free" &&
            configured.compiled == fixture.root / "accelerator", "Explicit storage override was ignored.");
    values.erase("HF_HUB_CACHE");
    require(model_storage({}, environment).hub == fixture.root / "legacy", "Legacy Hub override ignored.");
    values.erase("HUGGINGFACE_HUB_CACHE");
    require(model_storage({}, environment).hub == fixture.root / "hf-home" / "hub", "Wrong HF_HOME layout.");
    values.erase("HF_HOME");
    require(model_storage({}, environment).hub == home / ".cache" / "huggingface" / "hub",
            "Wrong Transcribe-compatible default.");
    require(compiled_cache(storage, "onnx") == fs::canonical(fixture.root) / storage.compiled.lexically_relative(fixture.root) / "onnx",
            "Wrong compiled state directory.");
    require(compiled_cache(storage, "cpu") != compiled_cache(storage, "onnx"), "Providers overlap.");
    require(fs::is_empty(fixture.root), "Storage discovery modified the filesystem.");
    storage.compiled = storage.registry / "compiled";
    require_error(ModelErrorCode::storage, [&] { (void)compiled_cache(storage, "onnx"); });
}

void resolution() {
    Fixture fixture;
    const ModelStorage storage{fixture.root / u8"r\u00e9gistry", fixture.root / u8"\u6a21\u578b",
                               fixture.root / "compiled"};
    const auto repository = storage.hub / "models--fixtures--test";
    const auto snapshot = repository / "snapshots" / pinned;
    const auto legacy = repository / "snapshots" / moved;
    const auto explicit_file = fixture.root / u8"caf\u00e9" / "renamed.bin";
    require_error(ModelErrorCode::cache_miss, [&] { (void)resolve_model(single, storage); });
    require(fs::is_empty(fixture.root), "Cache miss created storage.");
    write(snapshot / weights.name, "abc");
    write(snapshot / config.name, "hello");
    const auto before = fs::last_write_time(snapshot / weights.name);
    auto found = resolve_model(multi, storage);
    require(found.source == ModelSource::hub_snapshot && found.snapshot_revision == pinned,
            "Pinned Hub snapshot was ignored.");
    require(found.files == std::vector{fs::canonical(snapshot / weights.name),
                                       fs::canonical(snapshot / config.name)}, "Wrong file set or ordering.");
    require(fs::equivalent(found.files.front(), snapshot / weights.name) &&
            fs::last_write_time(snapshot / weights.name) == before &&
            !fs::exists(storage.registry), "Existing weights were copied or modified.");

    write(explicit_file, "abc");
    found = resolve_model(single, storage, explicit_file);
    require(found.source == ModelSource::explicit_path && found.files.front() == fs::canonical(explicit_file),
            "Explicit Unicode file was ignored.");
    require(resolve_model(multi, storage, snapshot).files.size() == 2, "Explicit directory failed.");
    require_error(ModelErrorCode::cache_miss, [&] {
        (void)resolve_model(single, storage, fixture.root / "missing");
    });
    write(explicit_file, "abd");
    require_error(ModelErrorCode::integrity, [&] { (void)resolve_model(single, storage, explicit_file); });

    const auto registered = storage.registry / "models--fixtures--test" / "snapshots" / pinned;
    write(registered / weights.name, "abc");
    require(resolve_model(single, storage).source == ModelSource::registry, "Registry priority lost.");
    fs::remove_all(storage.registry);
    fs::rename(snapshot, legacy);
    write(repository / "refs" / "main", moved.c_str());
    found = resolve_model(multi, storage);
    require(found.snapshot_revision == moved && fs::equivalent(found.files.front(), legacy / weights.name),
            "Verified moved snapshot was not reused in place.");
    write(snapshot / weights.name, "abd");
    require_error(ModelErrorCode::integrity, [&] { (void)resolve_model(single, storage); });
    fs::remove(snapshot / weights.name);
    fs::create_directories((snapshot / config.name).parent_path());
    fs::rename(legacy / config.name, snapshot / config.name);
    require_error(ModelErrorCode::cache_miss, [&] { (void)resolve_model(multi, storage); });

    const auto blob = repository / "blobs" / weights.sha256;
    write(blob, "abd");
    found = resolve_model(single, storage);
    require(found.snapshot_revision == moved, "A blob digest in a filename was trusted by itself.");
    write(blob, "abc");
    require(resolve_model(single, storage).source == ModelSource::hub_blob, "Verified legacy blob was ignored.");

#ifndef _WIN32
    fs::create_symlink(fs::path("../../blobs") / weights.sha256, snapshot / weights.name);
    found = resolve_model(single, storage);
    require(found.snapshot_revision == pinned && found.files.front() == fs::canonical(blob),
            "A standard Hub snapshot link was not reused.");
    fs::remove(snapshot / weights.name);
    write(explicit_file, "abc");
    fs::create_symlink(explicit_file, snapshot / weights.name);
    require_error(ModelErrorCode::integrity, [&] { (void)resolve_model(single, storage); });
#endif

    for (const auto* invalid : {"..", "dir/../x", "dir//x", "dir/COM1.txt", "a\\weights", "a:stream"}) {
        auto manifest = single;
        manifest.files.front().name = invalid;
        require_error(ModelErrorCode::invalid_manifest, [&] { (void)resolve_model(manifest, storage); });
    }
    auto invalid_revision = single;
    invalid_revision.revision = "main";
    require_error(ModelErrorCode::invalid_manifest, [&] { (void)resolve_model(invalid_revision, storage); });
    auto duplicate = single;
    duplicate.files.push_back({"WEIGHTS.gguf", weights.bytes, weights.sha256});
    require_error(ModelErrorCode::invalid_manifest, [&] { (void)resolve_model(duplicate, storage); });
    duplicate.files.back().name = "WEIGHTS.gguf/child";
    require_error(ModelErrorCode::invalid_manifest, [&] { (void)resolve_model(duplicate, storage); });
    std::stop_source stop;
    stop.request_stop();
    require_error(ModelErrorCode::cancelled, [&] { (void)resolve_model(single, storage, {}, stop.get_token()); });
}

void local_import() {
    Fixture fixture;
    const ModelStorage storage{fixture.root / u8"r\u00e9gistry", fixture.root / "hub", fixture.root / "compiled"};
    const auto source = fixture.root / u8"caf\u00e9";
    const auto snapshots = storage.registry / "models--fixtures--test" / "snapshots";
    const auto published = snapshots / pinned;
    write(source / weights.name, "abc");
    write(source / config.name, "hello");
    auto manifest = multi;
    require_error(ModelErrorCode::invalid_manifest, [&] { (void)import_model(manifest, storage, source); });
    require(!fs::exists(storage.registry), "Missing notice modified the registry.");
    manifest.notice = "Synthetic model fixture\nLicense: CC0-1.0\n";

    std::stop_source stop;
    const ModelInstallOptions cancel{stop.get_token(), [&](InstallProgress p) {
        if (p.phase == InstallPhase::verifying)
            stop.request_stop();
    }};
    require_error(ModelErrorCode::cancelled, [&] { (void)import_model(manifest, storage, source, cancel); });
    require(fs::is_empty(snapshots), "Cancelled import left a stage or published model.");

    const auto leftover = snapshots / ".planb-partial-fixture";
    write(leftover / weights.name, "abc");
    write(leftover / config.name, "hello");
    require_error(ModelErrorCode::cache_miss, [&] { (void)resolve_model(manifest, storage); });
    write(source / config.name, "hellx");
    require_error(ModelErrorCode::integrity, [&] { (void)import_model(manifest, storage, source); });
    require(!fs::exists(published), "Import published a mismatched model.");
    write(source / config.name, "hello");

    write(published / weights.name, "abc");
    require_error(ModelErrorCode::storage, [&] { (void)import_model(manifest, storage, source); });
    require(!fs::exists(published / config.name), "Import overwrote an existing partial snapshot.");
    fs::remove_all(published);

    std::vector<InstallProgress> progress;
    const auto result = import_model(manifest, storage, source, {{}, [&](InstallProgress p) {
        progress.push_back(p);
    }});
    require(result.source == ModelSource::registry && result.snapshot_revision == pinned &&
            result.files.size() == 2, "Import did not publish the pinned file set.");
    require(!fs::equivalent(source / weights.name, result.files.front()), "Local import did not make its own copy.");
    require(fs::equivalent(result.files.front(), published / weights.name), "Imported weights are not in the registry.");
    require(progress.size() >= 4 && progress.front().phase == InstallPhase::waiting &&
            progress.back().phase == InstallPhase::ready && progress.back().bytes == 8,
            "Import did not report complete bounded progress.");
    std::uint64_t received = 0;
    for (const auto& event : progress) {
        require(event.total_bytes == 8 && event.bytes >= received && event.bytes <= event.total_bytes,
                "Import progress is not monotonic within the pinned total.");
        received = event.bytes;
    }

    std::ifstream notice(published / ".planb-notice.txt", std::ios::binary);
    require(std::string(std::istreambuf_iterator<char>(notice), {}) == manifest.notice,
            "The published notice differs from the trusted notice.");
    const auto provider = compiled_cache(storage, "onnx");
    write(provider / "compiled-test.bin", "cache");
    fs::remove_all(storage.compiled);
    const auto offline = acquire_model(manifest, storage, {.offline = true});
    require(offline.files == resolve_model(manifest, storage).files &&
            fs::exists(leftover / weights.name) && fs::exists(published / ".planb-notice.txt"),
            "Removing provider state did not preserve the shared snapshots.");
}

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 2, "Provide one model test case.");
        const std::string_view mode = argv[1];
        if (mode == "locations")
            locations();
        else if (mode == "resolution")
            resolution();
        else if (mode == "import")
            local_import();
        else
            throw std::runtime_error("Unknown model test case.");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
