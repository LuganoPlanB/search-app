// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../app/desktop/application.hpp"
#include "../app/desktop/providers.hpp"
#include "../app/source_file.hpp"
#include "../app/wire.hpp"

#include <SDL3/SDL.h>
#include <planb/search.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace {

using namespace planb::app;
using namespace planb::app::desktop;
using namespace std::chrono_literals;

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

class FixtureRoot {
public:
    FixtureRoot() {
        // Keep the corpus separate from the deeper capture directory on Windows.
        const auto base = fs::current_path();
        std::random_device random;
        for (int attempt = 0; attempt < 8; ++attempt) {
            path = base / ("f" + std::to_string(random() % 1'000'000));
            if (fs::create_directory(path))
                return;
        }
        throw std::runtime_error("Could not reserve a short fixture directory");
    }

    FixtureRoot(const FixtureRoot&) = delete;
    FixtureRoot& operator=(const FixtureRoot&) = delete;

    ~FixtureRoot() {
        std::error_code error;
        fs::remove_all(path, error);
    }

    fs::path path;
};

class FixturePicker final : public FolderPicker {
public:
    explicit FixturePicker(fs::path folder) : folder_(std::move(folder)) {}
    void open(SDL_Window*) override { ++calls_; }
    bool pending() const override { return false; }
    std::optional<FolderChoice> take() override {
        if (returned_ == calls_)
            return std::nullopt;
        returned_ = calls_;
        return FolderChoice{folder_, {}};
    }
    int calls() const { return calls_; }

private:
    fs::path folder_;
    int calls_ = 0;
    int returned_ = 0;
};

void file(const fs::path& path) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path);
    out << "Synthetic fixture for local search verification.\n";
    require(out.good(), "Could not create fixture");
}

void fixtures(const fs::path& folder) {
    fs::create_directories(folder / "Survey correspondence");
    file(folder / "Survey scope.pdf");
    file(folder / "2026" / "Field notes" / "Survey field notes.txt");
    file(folder / "2026" / "Field notes" / native_path("Café 東京 survey notes.txt"));
    file(folder / "2026" / "Field notes" / "Field survey - North transect.txt");
    file(folder / "2026" / "Field notes" / "Field survey - Site visits.md");
    file(folder / "Reference maps" / "Field survey - annotated site map.pdf");
    file(folder / "Reference maps" / "Field survey - plot boundaries.geojson");
    file(folder / "Reports" / "Field survey - June findings.pdf");
    file(folder / "Reports" / "Field survey - participant log.csv");
    file(folder / "Recordings" / "Field survey - evening handover.wav");
    file(folder / "Recordings" / "Field survey - west plot transcript.md");
    file(folder / "Research library" / "North study" / "Original submissions" / "Field team" /
        "Survey methods and observations from the extended monitoring period.txt");
    for (auto number = 1; number <= 270; ++number)
        file(folder / "Survey archive" / ("Survey observation " + std::to_string(number) + ".md"));
}

void key(Application& app, SDL_Keycode code, bool down, SDL_Keymod mod) {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.windowID = app.window_id();
    event.key.key = code;
    event.key.scancode = SDL_GetScancodeFromKey(code, nullptr);
    event.key.mod = mod;
    event.key.down = down;
    require(SDL_PushEvent(&event), "Could not send keyboard event");
    require(app.frame(), "Workspace closed while sending a key");
}

void tap(Application& app, SDL_Keycode code, SDL_Keymod mod = SDL_KMOD_NONE) {
    key(app, code, true, mod);
    key(app, code, false, SDL_KMOD_NONE);
}

void type(Application& app, const char* value) {
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_INPUT;
    event.text.windowID = app.window_id();
    event.text.text = value;
    require(SDL_PushEvent(&event), "Could not send text event");
    require(app.frame(), "Workspace closed while typing");
}

void replace(Application& app, const char* value) {
    tap(app, SDLK_A, SDL_KMOD_CTRL);
    type(app, value);
}

template<class Condition>
void await(Condition done, const char* message) {
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    while (!done()) {
        require(std::chrono::steady_clock::now() < deadline, message);
        SDL_Delay(5);
    }
}

template<class Condition>
void settled(Application& app, Condition done, const char* message) {
    await([&] {
        require(app.frame(), "Workspace closed before settling");
        const auto view = app.search_view();
        return view.has_snapshot && !view.searching && view.error.empty() && done(view);
    }, message);
}

void index_journey(const fs::path& folder) {
    WorkspaceSearch work;
    work.choose(folder);
    work.search({"survey scope", ItemKind::files, "pdf"});
    await([&] {
        const auto view = work.view();
        return view.has_snapshot && !view.searching && view.matches->size() == 1 &&
            view.matches->front().kind == PLANB_SEARCH_KIND_FILE;
    }, "File and extension filters did not narrow the installed-SDK results");
    work.pause();
    require(work.view().index == IndexState::paused, "Pause did not update index state");
    work.search({"survey", ItemKind::folders, {}});
    await([&] {
        const auto view = work.view();
        return view.index == IndexState::paused && !view.searching && view.matches->size() == 2 &&
            std::ranges::all_of(*view.matches, [](const Match& value) {
                return value.kind == PLANB_SEARCH_KIND_DIRECTORY;
            });
    }, "Paused snapshot did not support directory-only search");
    work.refresh();
    await([&] { return work.view().index == IndexState::ready; }, "Resume did not reacquire the snapshot");
    work.choose(folder / "not present");
    await([&] {
        const auto view = work.view();
        return (view.index == IndexState::unavailable || view.index == IndexState::denied) &&
            !view.has_snapshot && view.matches->empty();
    }, "Unavailable scope retained matches from a different folder");
#ifndef _WIN32
    if (geteuid() != 0) {
        const auto restricted = folder.parent_path() / "restricted fixture";
        fs::create_directories(restricted);
        fs::permissions(restricted, fs::perms::none, fs::perm_options::replace);
        try {
            work.choose(restricted);
            await([&] {
                const auto view = work.view();
                return (view.index == IndexState::denied || view.index == IndexState::unavailable) &&
                    !view.has_snapshot && view.matches->empty();
            }, "A folder without read permission was reported as indexed");
        } catch (...) {
            fs::permissions(restricted, fs::perms::owner_all, fs::perm_options::replace);
            throw;
        }
        fs::permissions(restricted, fs::perms::owner_all, fs::perm_options::replace);
    }
#endif
}

void keyboard_journey(const fs::path& output, WindowOptions window) {
    const FixtureRoot fixture;
    const auto folder = fixture.path / "Synthetic project files";
    window.private_base = fixture.path / "private";
    fixtures(folder);
    auto picker = std::make_unique<FixturePicker>(folder);
    const auto* fixture_picker = picker.get();
    Application app(window, std::move(picker));
    require(app.frame(), "Workspace did not open");
    require(app.frame(output / "first-run.bmp"), "Could not render first run");
    tap(app, SDLK_O, SDL_KMOD_CTRL);
    require(fixture_picker->calls() == 1, "Keyboard folder selection did not reach the platform boundary");
    settled(app, [](const SearchView& view) { return !view.matches->empty(); }, "Folder browse did not settle");
    tap(app, SDLK_F, SDL_KMOD_CTRL);
    require(app.search_focused(), "Ctrl+F did not focus the search field");

    type(app, "no such record here");
    settled(app, [](const SearchView& view) { return view.matches->empty(); }, "Empty result did not settle");
    app.frame(output / "no-results.bmp");
    for (const auto* rapid : {"s", "sur", "survey obser", "survey no such file", "survey"})
        replace(app, rapid);
    settled(app, [](const SearchView& view) { return view.limited && view.matches->size() >= 250; },
        "A superseded query settled instead of the latest search");
    require(app.rendered_rows() < 30, "Result rows were not virtualized");

    replace(app, "Café 東京");
    settled(app, [](const SearchView& view) {
        return view.matches->size() == 1 && view.matches->front().name == "Café 東京 survey notes.txt";
    }, "Unicode input or filename display lost characters");

    replace(app, "survey ");
    settled(app, [](const SearchView& view) { return !view.matches->empty(); }, "Prefix search did not settle");
    replace(app, "survey methods");
    settled(app, [](const SearchView& view) {
        return view.matches->size() == 1 && view.matches->front().path.size() > 125;
    }, "Long path did not survive the installed SDK journey");
    tap(app, SDLK_DOWN);
    const auto selected = app.selected_path();
    require(!selected.empty(), "Keyboard down did not select a result");
    replace(app, "survey methods and");
    settled(app, [&](const SearchView& view) {
        return view.matches->size() == 1 && view.matches->front().path == selected;
    }, "Narrowing did not return the same result");
    require(app.selected_path() == selected, "Selection did not stay anchored to the file path");
    app.frame(output / "long-path.bmp");

    require(app.search_focused(), "Result arrows stole focus from the search field");
    replace(app, "field survey");
    settled(app, [](const SearchView& view) { return !view.limited && view.matches->size() == 8; },
        "Final search did not settle");
    tap(app, SDLK_DOWN);
    const auto before = app.selected_path();
    tap(app, SDLK_DOWN);
    require(!before.empty() && app.selected_path() != before, "Keyboard result selection did not move");
    require(app.frame(output / "search-results.bmp"), "Could not render search results");
    index_journey(folder);
}

void semantic_exclusions(const fs::path& runtime, const fs::path& models) {
    FixtureRoot fixture;
    const auto folder = fixture.path / "watched";
    file(folder / "public" / "travel.md");
    file(folder / ".notes.txt");
    file(folder / ".excluded" / "private.txt");
    LocalSettings settings;
    settings.runtime = utf8(runtime);
    settings.embedding = settings.reranking = ModelChoice::automatic;
    settings.embedding_directory = utf8(models / "e5-int8");
    settings.reranker_directory = utf8(models / "mmarco-int8");
    WorkspaceSearch work;
    work.configure(settings, fixture.path / "private");
    work.choose(folder);
    work.search({"railway", ItemKind::files, {}});
    await([&] {
        const auto view = work.view();
        return view.has_snapshot && !view.local.busy && !view.searching && view.local.reranking.device == "CPU";
    }, "CPU semantic search did not settle");
    const auto view = work.view();
    require(view.error.empty() && view.matches->size() == 1 && view.matches->front().name == "travel.md" &&
        !view.matches->front().evidence.empty() && view.matches->front().evidence.front().kind == EvidenceKind::semantic,
        "Expected only the visible semantic document in desktop results");
}

void local_contract(const fs::path& folder, const fs::path& private_base) {
    // Simulate an existing, correctly versioned passage that the current
    // root's descendant policy excludes. This also runs without model files.
    auto scope = private_base / "source";
    const auto hidden = scope / ".excluded";
    file(hidden / "private.txt");
    const auto doc = read_document(hidden, hidden / "private.txt");
    require(doc.has_value(), "The explicitly selected root should be searchable");
    const planb_search_semantic_source old{{doc->path.data(), doc->path.size()}, {},
        {doc->revision.data(), doc->revision.size()}};
    require(!semantic_access(&scope, &old), "Previously indexed passage bypassed descendant exclusions");

    LocalSettings stored;
    stored.hardware = true;
    stored.experimental_gpu = true;
    stored.openvino_runtime = utf8(private_base / "openvino_c.dll");
    stored.experimental_embedding_directory = utf8(private_base / "embedding-fp16");
    stored.experimental_reranker_directory = utf8(private_base / "ranking-float");
    stored.filters = ModelChoice::pinned;
    stored.reranking = ModelChoice::automatic;
    stored.filter_model = utf8(private_base / "missing-botpsy.gguf");
    write_settings(private_base, stored);
    const auto loaded = read_settings(private_base);
    require(loaded.experimental_gpu && loaded.openvino_runtime == stored.openvino_runtime &&
        loaded.experimental_embedding_directory == stored.experimental_embedding_directory &&
        loaded.experimental_reranker_directory == stored.experimental_reranker_directory,
        "Experimental device and independent paths did not persist");
    require(loaded.hardware && loaded.filters == ModelChoice::pinned && loaded.reranking == ModelChoice::automatic &&
        loaded.filter_model == stored.filter_model && loaded.speech == ModelChoice::off,
        "Offline settings did not round trip with transcription off by default");

    const auto private_index = private_scope(private_base, folder);
    require(private_scope(private_base, folder) == private_index, "Private scope moved after reopening");
    bool rejected = false;
    try { private_scope(folder / "unsafe-profile", folder); }
    catch (const std::exception&) { rejected = true; }
    require(rejected, "Index storage was admitted within a watched folder");

    require(!inspect_conditions({{"modified_from", "2026-02-31"}}).ready,
        "The installed SDK admitted an invalid edited date");
    require(inspect_conditions({{"extension", "pdf"}}).ready,
        "The installed SDK rejected a valid edited filter");

    const auto check_launcher = [](const fs::path& root) {
        bool executed = false;
        const auto launcher = [&](const fs::path&) { executed = true; return true; };
        require(!open_selected(root, u"Open this shortcut.lnk", launcher) && !executed,
            "Shortcut was delivered to the file launcher");
        require(!open_selected(root, u"../outside.pdf", launcher) && !executed,
            "A source outside the selected folder was delivered to the launcher");
        require(open_selected(root, u"Harbor plan.pdf", launcher) && executed,
            "An explicit action on a readable local PDF did not reach the platform boundary");
    };
    auto native_folder = folder;
    check_launcher(native_folder.make_preferred());
#ifdef _WIN32
    check_launcher(fs::path(folder.generic_u8string()));
#endif

    const planb_llm_selection fallback{PLANB_LLM_ONNX_HARDWARE, PLANB_LLM_DEVICE_CPU, 0, 0,
        PLANB_LLM_PLACEMENT_CPU, PLANB_LLM_PLACEMENT_UNKNOWN, PLANB_LLM_NO_INSTALLED_PROVIDER, 0, 0};
    require(onnx_status(fallback).device == "Unconfirmed", "Admitted fallback was mistaken for a successful run");
    auto successful = fallback;
    successful.run_succeeded = 1;
    require(onnx_status(successful).device == "CPU fallback", "Confirmed CPU fallback was hidden");
    const planb_llm_selection direct{PLANB_LLM_OPENVINO_NPU, PLANB_LLM_DEVICE_NPU, 0, 0,
        PLANB_LLM_PLACEMENT_UNKNOWN, PLANB_LLM_PLACEMENT_UNKNOWN, PLANB_LLM_SELECTED, PLANB_LLM_PHASE_READY, 0};
    require(onnx_status(direct).device == "NPU" && onnx_status(direct).availability == "Experimental · ready",
        "A compiled experimental session was labeled as a completed run");
    require(safe_text("<span>plain</span>\t\u202e") == "<span>plain</span> �",
        "Excerpt controls were not escaped while preserving literal text");

    WorkspaceSearch work;
    work.configure(loaded, private_base);
    work.choose(folder);
    work.search({"Harbor", ItemKind::all, {}, {{"extension", "pdf"}}});
    await([&] {
        const auto view = work.view();
        return view.has_snapshot && !view.searching && !view.local.busy && view.matches->size() == 1 &&
            view.matches->front().name == "Harbor plan.pdf";
    }, "The installed SDK did not apply the edited predicate to the folder search");
    work.search({"Culvert", ItemKind::all, "PDF", {}});
    await([&] {
        const auto view = work.view();
        return !view.searching && view.matches->size() == 1 && view.matches->front().name == "Culvert design.PDF";
    }, "The basic extension filter did not match case-insensitively");
    const Filter combined{"Culvert", ItemKind::files, "PDF", {{"extension", "pdf"}, {"under", "Site records"}}};
    require(inspect_filters(combined).ready, "Equivalent basic and edited extensions conflicted");
    work.search(combined);
    await([&] {
        const auto view = work.view();
        return !view.searching && view.error.empty() && view.matches->size() == 1 &&
            view.matches->front().name == "Culvert design.PDF";
    }, "Combining basic and edited file restrictions changed the admitted result");
    const Filter conflict{"Culvert", ItemKind::all, "txt", {{"extension", "pdf"}}};
    require(!inspect_filters(conflict).ready, "Conflicting extension controls became an applicable filter");
    work.search(conflict);
    await([&] {
        const auto view = work.view();
        return !view.searching && view.matches->empty() && view.error.find("conflicts") != std::string::npos;
    }, "Conflicting extensions returned results or hid the reason");
    for (const auto& folders : {Filter{"records", ItemKind::folders, "pdf", {{"under", "Site records"}}},
            Filter{"records", ItemKind::all, {}, {{"kind", "directory"}, {"under", "Site records"}}}}) {
        require(inspect_filters(folders).ready, "A supported folder-only restriction was blocked");
        work.search(folders);
        await([&] {
            const auto view = work.view();
            return !view.searching && view.error.empty() && view.matches->size() == 1 &&
                view.matches->front().kind == PLANB_SEARCH_KIND_DIRECTORY && view.matches->front().name == "Site records";
        }, "Folder-only search did not preserve scope or exclude matching files");
    }
    work.propose_filters("Find PDF files");
    await([&] {
        const auto view = work.view();
        return !view.preview.busy && !view.preview.ready && view.preview.status.find("literal") != std::string::npos &&
            view.local.filters.availability == "Missing local model";
    }, "Missing BotPsy did not preserve the literal query");
    work.transcribe(u"Harbor interview.wav");
    await([&] {
        const auto view = work.view();
        return !view.local.transcribing && view.local.message.find("enable transcript") != std::string::npos;
    }, "Transcription proceeded without explicit opt-in");
    auto speech = loaded;
    speech.speech = ModelChoice::pinned;
    speech.transcribe = {utf8(private_base / "approved-transcribe-fixture"), "1", std::string(64, '0')};
    speech.transcribe_version = "3.0.0-fixture";
    speech.speech_model = utf8(private_base / "missing-whisper.bin");
    work.configure(speech, private_base);
    work.transcribe(u"Harbor interview.wav");
    await([&] {
        const auto view = work.view();
        return !view.local.transcribing && view.local.speech.availability == "Missing local model" &&
            view.local.message.find("speech model file is missing") != std::string::npos;
    }, "The opted-in transcript request did not report its missing local model");
}

void details_journey(const fs::path& output, WindowOptions window) {
    const FixtureRoot fixture;
    const auto folder = fixture.path / "Synthetic Harbor Records";
    window.private_base = fixture.path / "private";
    file(folder / "Harbor survey archive.zip");
    file(folder / "Harbor interview.wav");
    file(folder / "Harbor plan.pdf");
    file(folder / "Site records" / "Culvert design.PDF");
    file(folder / "Site records" / "Culvert summary.txt");
    file(folder / "Site records" / "Site records overleaf.pdf");
    file(folder / "Open this shortcut.lnk");
    file(fixture.path / "outside.pdf");
    local_contract(folder, window.private_base);

#ifndef _WIN32
    if (geteuid() != 0) {
        const auto restricted = folder / "Unreadable department";
        file(restricted / "Private harbor log.txt");
        fs::permissions(restricted, fs::perms::none, fs::perm_options::replace);
        try {
            WorkspaceSearch partial;
            partial.choose(folder);
            partial.search({"Harbor", ItemKind::all, {}, {}});
            await([&] {
                const auto view = partial.view();
                return view.index == IndexState::partial && !view.searching && !view.matches->empty() &&
                    view.skipped > 0;
            }, "A partial SDK inventory did not preserve visible matches and report skipped entries");
        } catch (...) {
            fs::permissions(restricted, fs::perms::owner_all, fs::perm_options::replace);
            throw;
        }
        fs::permissions(restricted, fs::perms::owner_all, fs::perm_options::replace);
    }
#endif

    size_t launched = 0;
    const auto launcher = [&](const fs::path&) { ++launched; return true; };
    // The portable SDK supplies real filename results and missing-input states.
    // Preserve those and inject only provider evidence unavailable on this host.
    const auto present = [](SearchView& view) {
        const planb_llm_selection fallback{PLANB_LLM_ONNX_HARDWARE, PLANB_LLM_DEVICE_CPU, 0, 0,
            PLANB_LLM_PLACEMENT_CPU, PLANB_LLM_PLACEMENT_UNKNOWN, PLANB_LLM_NO_INSTALLED_PROVIDER, 0, 1};
        view.local.reranking = onnx_status(fallback);
        view.local.reranking.availability = "Simulated run";
        view.local.reranking.detail = "Simulated provider result. " + view.local.reranking.detail;
        view.local.content.availability = "Partial index";
        if (view.preview.status.find("Search text stays literal") != std::string::npos) {
            view.preview = {{{"extension", "pdf"}}, "Synthetic read-only proposal", "Extension: pdf", false, true};
        }
        auto visible = std::make_shared<std::vector<Match>>(*view.matches);
        for (auto& row : *visible) {
            if (row.name == "Harbor survey archive.zip") {
                const std::string member = "Survey reports/Intake notes.pdf";
                const std::string snippet = "Synthetic record. The team marked <east pier> as the next inspection site.";
                planb_search_content_hit hit{};
                hit.location_kind = PLANB_SEARCH_CONTENT_LOCATION_PAGE;
                hit.location = 4;
                hit.ipath = {member.data(), member.size()};
                hit.passage = {snippet.data(), snippet.size()};
                row.evidence.push_back(content_evidence(hit));
            }
            if (row.name == "Harbor interview.wav") {
                row.evidence.push_back({EvidenceKind::transcript, {},
                    "Synthetic recording cue. Meet at the gate before the morning survey.",
                    cue_time(11300) + " to " + cue_time(15200)});
            }
        }
        view.matches = std::move(visible);
    };
    Application app(window, std::make_unique<FixturePicker>(folder), launcher, present);
    app.frame();
    tap(app, SDLK_O, SDL_KMOD_CTRL);
    settled(app, [](const SearchView& view) {
        return !view.local.busy && view.local.filters.availability == "Missing local model" &&
            view.local.reranking.availability == "Missing runtime";
    }, "Missing model report did not settle in the app");
    tap(app, SDLK_F, SDL_KMOD_CTRL);
    type(app, "harbor survey archive");
    settled(app, [](const SearchView& view) { return view.matches->size() == 1; }, "Archive result did not settle");
    tap(app, SDLK_DOWN);
    tap(app, SDLK_RETURN);
    require(launched == 0, "Previewing a result opened its file");
    app.frame(output / "preview.bmp");
    tap(app, SDLK_ESCAPE);

    tap(app, SDLK_F, SDL_KMOD_CTRL);
    replace(app, "harbor interview");
    settled(app, [](const SearchView& view) {
        return view.matches->size() == 1 && view.matches->front().name == "Harbor interview.wav";
    }, "Transcript fixture result did not settle");
    tap(app, SDLK_DOWN);
    tap(app, SDLK_RETURN);
    app.frame(output / "transcript.bmp");
    tap(app, SDLK_RETURN, SDL_KMOD_CTRL);
    require(launched == 1, "An explicit keyboard file-open action did not reach the platform boundary");
    tap(app, SDLK_ESCAPE);

    tap(app, SDLK_F, SDL_KMOD_CTRL);
    replace(app, "shortcut");
    settled(app, [](const SearchView& view) {
        return view.matches->size() == 1 && view.matches->front().name.ends_with(".lnk");
    }, "Shortcut result did not settle");
    tap(app, SDLK_DOWN);
    tap(app, SDLK_RETURN);
    tap(app, SDLK_RETURN, SDL_KMOD_CTRL);
    require(launched == 1 && app.action_status().find("blocked") != std::string::npos,
        "Keyboard file-open action did not block the shortcut");
    app.frame(output / "blocked.bmp");
    tap(app, SDLK_ESCAPE);

    tap(app, SDLK_COMMA, SDL_KMOD_CTRL);
    app.frame(output / "settings.bmp");
    tap(app, SDLK_ESCAPE);
    tap(app, SDLK_F, SDL_KMOD_CTRL);
    replace(app, "Find PDF files");
    tap(app, SDLK_F, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
    tap(app, SDLK_P, SDL_KMOD_CTRL);
    await([&] {
        app.frame();
        const auto view = app.search_view();
        return !view.preview.busy && !view.preview.status.empty();
    }, "The filter preview request did not settle");
    app.frame();
    replace(app, "wav");
    app.frame(output / "filters.bmp");
    tap(app, SDLK_RETURN, SDL_KMOD_CTRL);
    settled(app, [](const SearchView& view) {
        return view.matches->size() == 1 && view.matches->front().name == "Harbor interview.wav";
    }, "The editable filter preview did not apply the changed extension");
}

void device_journey(const fs::path& output, WindowOptions window, const fs::path& folder,
                    std::string_view expected_device, const char* query) {
    Application app(window, std::make_unique<FixturePicker>(folder));
    app.frame();
    tap(app, SDLK_O, SDL_KMOD_CTRL);
    const auto started = std::chrono::steady_clock::now();
    const auto wait_for = [&](const auto& ready, const char* failure) {
        while (std::chrono::steady_clock::now() - started < 120s) {
            require(app.frame(), "Workspace closed during the device journey");
            if (ready(app.search_view()))
                return;
            SDL_Delay(5);
        }
        std::cerr << "Embedding: " << app.search_view().local.embedding.availability
                  << ". Ranking: " << app.search_view().local.reranking.availability
                  << ". Content: " << app.search_view().local.content.availability << '\n';
        throw std::runtime_error(failure);
    };
    wait_for([](const SearchView& view) { return view.has_snapshot; }, "Filename snapshot unavailable");
    const auto feedback = std::chrono::steady_clock::now();
    tap(app, SDLK_F, SDL_KMOD_CTRL);
    type(app, "QJ-706");
    wait_for([](const SearchView& view) {
        return std::ranges::any_of(*view.matches, [](const Match& row) { return row.name == "QJ-706-manual.txt"; });
    }, "Filename search did not return the control document");
    const auto feedback_ready = std::chrono::steady_clock::now();
    const bool indexing_during_filename_search = app.search_view().local.busy;
    replace(app, query);
    const auto typed = std::chrono::steady_clock::now();
    wait_for([&](const SearchView& view) {
        return !view.local.busy && !view.searching && !view.matches->empty() &&
            view.local.embedding.device == expected_device && view.local.reranking.device == expected_device &&
            view.local.embedding.availability.ends_with("ran") && view.local.reranking.availability.ends_with("ran");
    }, "The query did not execute on both selected model sessions");
    const auto stable = std::chrono::steady_clock::now();
    const auto observed = app.search_view();
    require(app.frame(output / "search.bmp"), "Search capture failed");
    tap(app, SDLK_COMMA, SDL_KMOD_CTRL);
    require(app.frame(output / "devices.bmp"), "Device capture failed");
    if (window.font_scale >= 2.0f) {
        SDL_Event scroll{};
        scroll.type = SDL_EVENT_MOUSE_WHEEL;
        scroll.wheel.windowID = app.window_id();
        scroll.wheel.y = -4;
        scroll.wheel.integer_y = -4;
        scroll.wheel.mouse_x = static_cast<float>(window.width) * 0.5f;
        scroll.wheel.mouse_y = static_cast<float>(window.height) * 0.5f;
        require(SDL_PushEvent(&scroll), "Could not scroll the device panel");
        app.frame();
        require(app.frame(output / "devices-scroll.bmp"), "Scrolled device capture failed");
    }

    int width = 0, height = 0;
    auto* handle = SDL_GetWindowFromID(app.window_id());
    require(SDL_GetWindowSizeInPixels(handle, &width, &height), "Could not read the capture viewport");
    const auto ms = [](auto duration) { return std::chrono::duration<double, std::milli>(duration).count(); };
    std::cout << "{\"width\":" << width << ",\"height\":" << height << ",\"font_scale\":" << window.font_scale
              << ",\"display_scale\":" << SDL_GetWindowDisplayScale(handle)
              << ",\"driver\":" << quote(SDL_GetCurrentVideoDriver()) << ",\"filename_feedback_ms\":" << ms(feedback_ready - feedback)
              << ",\"indexing_during_filename_search\":" << (indexing_during_filename_search ? "true" : "false")
              << ",\"stable_ms\":" << ms(stable - typed) << ",\"embedding\":" << quote(observed.local.embedding.device)
              << ",\"reranking\":" << quote(observed.local.reranking.device) << ",\"rows\":[";
    bool first = true;
    for (const auto& row : *observed.matches) {
        std::cout << (first ? "" : ",") << quote(row.path);
        first = false;
    }
    std::cout << "]}\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string_view(argv[1]) == "semantic-exclusions") {
            semantic_exclusions(native_path(argv[2]), native_path(argv[3]));
            return 0;
        }
        require(argc == 5 || argc == 6 || argc == 10, "Expected output, width, height, text scale, and optional mode");
        const auto output = native_path(argv[1]);
        fs::create_directories(output);
        WindowOptions window{std::stoi(argv[2]), std::stoi(argv[3]), std::stof(argv[4]) / 100, {}};
        if (argc == 10) {
            require(std::string_view(argv[5]) == "device", "Expected device journey mode");
            window.private_base = native_path(argv[7]);
            device_journey(output, window, native_path(argv[6]), argv[8], argv[9]);
        } else if (argc == 6 && std::string_view(argv[5]) == "details") {
            details_journey(output, window);
            std::cout << "Preview provenance, missing model, fallback, typed filters and explicit file opening passed\n";
        } else {
            keyboard_journey(output, window);
            std::cout << "Search, folder action, virtual list, rapid input, filters, stable selection, pause and resume passed\n";
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
