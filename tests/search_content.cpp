#include <planb/search.h>
#include "recoll_response.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Content = std::unique_ptr<planb_search_content, decltype(&planb_search_content_release)>;
using Report = std::unique_ptr<planb_search_content_report, decltype(&planb_search_content_report_release)>;
using Results = std::unique_ptr<planb_search_content_results, decltype(&planb_search_content_results_release)>;

void require(bool condition, const char *description, planb_search_status result = {}) {
    if (!condition) {
        std::cerr << description << " (status " << result.code << ", domain " << result.domain
                  << ", detail " << result.detail << ")\n";
        std::exit(1);
    }
}

planb_search_status open(const fs::path &bundle, const fs::path &profile, planb_search_content **out) {
    const auto bundle_path = bundle.u16string();
    const auto profile_path = profile.u16string();
    const std::vector<uint16_t> bundle_units(bundle_path.begin(), bundle_path.end());
    const std::vector<uint16_t> profile_units(profile_path.begin(), profile_path.end());
    const planb_search_content_options options{PLANB_SEARCH_CONTENT_OPTIONS_V1_SIZE, 0,
        bundle_units.data(), bundle_units.size(), profile_units.data(), profile_units.size()};
    return planb_search_content_open(&options, out);
}

void filename_available() {
    const planb_search_engine_options input{PLANB_SEARCH_ENGINE_OPTIONS_V1_SIZE,
        PLANB_SEARCH_ABI_VERSION, PLANB_SEARCH_CAP_FOLDER, 0};
    planb_search_engine *engine = nullptr;
    const auto result = planb_search_engine_open(&input, &engine);
    require(result.code == PLANB_SEARCH_OK && engine, "filename engine available", result);
    planb_search_engine_release(engine);
}

void contract() {
    planb_search_content *content = nullptr;
    auto result = planb_search_content_open(nullptr, &content);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT && !content, "null options", result);
    planb_search_content_options too_small{};
    too_small.size = sizeof(too_small) - 1;
    result = planb_search_content_open(&too_small, &content);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT && !content, "short options", result);
    planb_search_content_report *report = nullptr;
    result = planb_search_content_probe(nullptr, nullptr, &report);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT && !report, "null probe options and handle", result);
    size_t bytes = 9;
    require(!planb_search_content_report_json(nullptr, &bytes) && bytes == 0, "null report");
    planb_search_content_report_release(nullptr);
    planb_search_content_release(nullptr);
    result = planb_search_content_index(nullptr, nullptr, 0, nullptr);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT, "null index options and handle", result);
    planb_search_content_results *hits = nullptr;
    result = planb_search_content_query(nullptr, nullptr, nullptr, &hits);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT && !hits, "null query options and handle", result);
    int more = 1;
    require(planb_search_content_results_count(nullptr, &more) == 0 && !more, "null page count");
    planb_search_content_hit hit{};
    hit.size = sizeof(hit);
    result = planb_search_content_results_hit(nullptr, 0, &hit);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT, "null page hit", result);
    planb_search_content_results_release(nullptr);
#ifdef _WIN32
    result = open(L"relative bundle", L"relative profile", &content);
    require(result.code == PLANB_SEARCH_INVALID_ARGUMENT && !content, "absolute path required", result);
#else
    result = open("/bundle", "/profile", &content);
    require(result.code == PLANB_SEARCH_UNSUPPORTED && !content, "unsupported target", result);
#endif
    filename_available();
}

void protocol() {
    using namespace planb::content;
    const std::string header = "Recoll query: Query(example)\r\n";
    const std::string first = "url ZmlsZTovLy9DOi9jYWbDqS9hcmNoaXZlLnppcA== "
        "ipath aW5uZXIuemlwOmZpcnN0L2VudHJ5LnR4dA== mtype dGV4dC9wbGFpbg== "
        "title Q2Fmw6k= filename ZW50cnkudHh0 abstract NSA6ICZsdDt0YWc+ICZhbXA7bHQ7IENhZsOpG+KArgo= \r\n";
    const std::string second = "url ZmlsZTovLy9DOi9zYW1lLnR4dA== mtype dGV4dC9wbGFpbg== "
        "abstract LTEgOiBQcmVtacOocmUK \n";
    std::vector<ContentHit> hits;
    require(parse_recoll_output(header + "2 results\r\n" + first + second, 0, 2, hits) && hits.size() == 2,
        "parse tagged CRLF/LF rows with their exact count");
    require(hits[0].url == "file:///C:/caf\xc3\xa9/archive.zip" &&
        hits[0].ipath == "inner.zip:first/entry.txt" && hits[0].mime_type == "text/plain" &&
        hits[0].title == "Caf\xc3\xa9" && hits[0].filename == "entry.txt", "provenance and metadata decoding");
    require(hits[0].location == 5 && hits[0].passage == "<tag> &lt; Caf\xc3\xa9  ",
        "decode plain text once and neutralize controls");
    require(hits[1].location == 0 && hits[1].ipath.empty() && hits[1].passage == "Premi\xc3\xa8re",
        "missing location and member path");
    for (const auto *invalid : {"url ZmlsZTovLy9DOi9zYW1lLnR4dA==\n", "url ? mtype dGV4dC9wbGFpbg==\n",
        "url ZmlsZTovLy9DOi9zYW1lLnR4dA== mtype AB==\n",
        "url aHR0cDovL2V4YW1wbGUudGVzdC8= mtype dGV4dC9wbGFpbg==\n",
        "url ZmlsZTovLy9DOi9zYW1lLnR4dA== mtype dGV4dC9wbGFpbg== mtype dGV4dC9wbGFpbg==\n",
        "url ZmlsZTovLy9DOi9zYW1lLnR4dA== mtype dGV4dC9wbGFpbg== title 7aCA\n"}) {
        hits.clear();
        require(!parse_recoll_output(header + "1 results\n" + invalid, 0, 2, hits), "reject a malformed row");
    }
    hits.clear();
    require(!parse_recoll_output(header + "2 results (printing  1 max):\n" + first + second, 0, 1, hits),
        "reject excess page rows");
    hits.clear();
    require(!parse_recoll_output(header + "1 results\n" + first.substr(0, first.size() - 1), 0, 1, hits),
        "reject truncated row");
    require(parse_recoll_output(header + "0 results\n", 0, 1, hits) && hits.empty(), "valid empty result");
    require(parse_recoll_output(header + "Printing at most -2 results from first 2\n", 2, 2, hits) && hits.empty(),
        "valid page beyond the final row");
    require(parse_recoll_output(header + "Printing at most -1 results from first 1\n" + second, 1, 2, hits) &&
        hits.size() == 1, "valid tail page from a nonzero offset");
    require(literal_terms("\"caf\xc3\xa9\"* OR ^mtype:text$ -x [a?]") == "caf\xc3\xa9 OR mtype text x a",
        "plain search strips phrase, field, wildcard and anchor punctuation");
    require(valid_utf8("\xf0\x9f\x8c\x9f") && !valid_utf8("\xf4\x90\x80\x80") &&
        !valid_utf8("\xe0\x80\x80") && !valid_utf8(std::string_view("a\0b", 3)), "strict UTF-8 input");
}

#ifdef _WIN32
Content open_profile(const fs::path &bundle, const fs::path &profile) {
    planb_search_content *raw = nullptr;
    const auto result = open(bundle, profile, &raw);
    require(result.code == PLANB_SEARCH_OK && raw, "open private profile", result);
    return {raw, planb_search_content_release};
}

void probe_profile(const Content &content, const fs::path &report_path) {
    const planb_search_content_run run{PLANB_SEARCH_CONTENT_RUN_V1_SIZE, 60000, nullptr, nullptr};
    planb_search_content_report *raw = nullptr;
    const auto result = planb_search_content_probe(content.get(), &run, &raw);
    const Report report(raw, planb_search_content_report_release);
    require(result.code == PLANB_SEARCH_OK && report, "run capabilities with isolated PATH", result);
    size_t bytes = 0;
    const char *json = planb_search_content_report_json(report.get(), &bytes);
    std::ofstream file(report_path, std::ios::binary);
    require(json && bytes > 0 && file.write(json, bytes), "save capability JSON");
}

void native(const fs::path &root) {
    const auto bundle = root / L"relocated bundle";
    const auto profile1 = root / L"profiles" / L"first profile";
    const auto profile2 = root / L"profiles" / L"second profile";
    const std::string path_before = std::getenv("PATH");
    auto first = open_profile(bundle, profile1);
    const auto second = open_profile(bundle, profile2);
    planb_search_content *raw = nullptr;
    auto result = open(bundle, profile1, &raw);
    require(result.code == PLANB_SEARCH_BUSY && !raw, "same profile is locked", result);
    require(fs::is_regular_file(profile1 / L"recoll.conf") && fs::is_regular_file(profile2 / L"recoll.conf"),
        "separate configurations");

    unsigned polls = 0;
    planb_search_content_run run{PLANB_SEARCH_CONTENT_RUN_V1_SIZE, 60000, [](void *count) -> int {
        return ++*static_cast<unsigned *>(count) == 2;
    }, &polls};
    planb_search_content_report *report = nullptr;
    result = planb_search_content_probe(first.get(), &run, &report);
    require(result.code == PLANB_SEARCH_CANCELLED && !report && polls == 2, "cancel a started probe", result);
    run = {PLANB_SEARCH_CONTENT_RUN_V1_SIZE, 1, nullptr, nullptr};
    result = planb_search_content_probe(first.get(), &run, &report);
    require(result.code == PLANB_SEARCH_TIMED_OUT && !report, "whole child timeout", result);

    probe_profile(first, root / L"first report.json");
    probe_profile(second, root / L"second report.json");
    first.reset();
    first = open_profile(bundle, profile1);

    result = open(root / L"missing bundle", root / L"unused profile", &raw);
    require(result.code == PLANB_SEARCH_UNSUPPORTED && result.domain == PLANB_SEARCH_DOMAIN_RECOLL &&
        result.detail == PLANB_SEARCH_RECOLL_PACKAGE_MISSING && !raw && !fs::exists(root / L"unused profile"),
        "missing package preserves filename capability", result);
    const auto manifest = bundle / L"runtime-inputs.json";
    {
        std::ofstream corrupt(manifest, std::ios::binary | std::ios::app);
        require(static_cast<bool>(corrupt << ' '), "corrupt the disposable manifest");
    }
    result = open(bundle, root / L"corrupt profile", &raw);
    require(result.code == PLANB_SEARCH_IO_ERROR && result.domain == PLANB_SEARCH_DOMAIN_RECOLL &&
        result.detail == PLANB_SEARCH_RECOLL_PACKAGE_INVALID && !raw && !fs::exists(root / L"corrupt profile"),
        "reject corrupt manifest before provisioning", result);
    run.timeout_ms = 60000;
    result = planb_search_content_probe(first.get(), &run, &report);
    require(result.code == PLANB_SEARCH_IO_ERROR && result.detail == PLANB_SEARCH_RECOLL_PACKAGE_INVALID && !report,
        "reject manifest changed after open", result);
    require(path_before == std::getenv("PATH"), "parent PATH unchanged");
    filename_available();
}

const planb_search_content_run retrieval_run{PLANB_SEARCH_CONTENT_RUN_V1_SIZE, 30000, nullptr, nullptr};

void index(const Content &content, const std::vector<fs::path> &paths) {
    std::vector<std::vector<uint16_t>> storage;
    storage.reserve(paths.size());
    for (const auto &path : paths) {
        const auto text = path.u16string();
        storage.emplace_back(text.begin(), text.end());
    }
    std::vector<planb_search_content_file> files;
    files.reserve(paths.size());
    for (const auto &path : storage)
        files.push_back({path.data(), path.size()});
    const auto result = planb_search_content_index(content.get(), files.data(), files.size(), &retrieval_run);
    require(result.code == PLANB_SEARCH_OK, "index selected files with real Recoll", result);
}

Results query(const Content &content, std::string_view text, uint32_t mode = PLANB_SEARCH_CONTENT_LITERAL,
              uint32_t offset = 0, uint32_t limit = PLANB_SEARCH_CONTENT_PAGE_MAX, uint32_t location = 0) {
    const planb_search_content_query_options options{PLANB_SEARCH_CONTENT_QUERY_OPTIONS_V1_SIZE, mode,
        text.data(), text.size(), offset, limit, location, 0};
    planb_search_content_results *raw = nullptr;
    const auto result = planb_search_content_query(content.get(), &options, &retrieval_run, &raw);
    require(result.code == PLANB_SEARCH_OK && raw, "query real Recoll", result);
    return {raw, planb_search_content_results_release};
}

std::string_view text(planb_search_utf8_view value) {
    require(value.data && value.data[value.bytes] == '\0', "borrowed hit field is NUL-terminated");
    return {value.data, value.bytes};
}

planb_search_content_hit result_hit(const Results &page, size_t index) {
    planb_search_content_hit hit{};
    hit.size = sizeof(hit);
    const auto result = planb_search_content_results_hit(page.get(), index, &hit);
    require(result.code == PLANB_SEARCH_OK, "read typed hit", result);
    return hit;
}

void write_row(std::ostream &file, std::string_view label, const planb_search_content_hit &hit) {
    file << label << '\t' << text(hit.url) << '\t' << text(hit.ipath) << '\t' << text(hit.mime_type)
         << '\t' << text(hit.title) << '\t' << text(hit.filename) << '\t' << hit.location << '\n';
    require(static_cast<bool>(file), "write typed fields for direct comparison");
}

void retrieval(const fs::path &root) {
    const auto bundle = root / L"relocated bundle";
    const auto docs = root / L"documents";
    auto content = open_profile(bundle, root / L"retrieval profile");
    const auto isolated = open_profile(bundle, root / L"independent profile");
    index(content, {docs / L"one/same.txt", docs / L"two/same.txt", docs / L"caf\u00e9.txt",
        docs / L"metadata.html", docs / L"text.pdf", docs / L"three pages.pdf", docs / L"outer.zip"});
    index(isolated, {docs / L"unselected.txt"});

    std::ofstream rows(root / L"sdk rows.tsv", std::ios::binary);
    std::set<std::string> duplicate_urls;
    for (uint32_t offset = 0; offset < 2; ++offset) {
        const auto page = query(content, "cardinalquartz", PLANB_SEARCH_CONTENT_LITERAL, offset, 1);
        int more = 0;
        require(planb_search_content_results_count(page.get(), &more) == 1 && more == (offset == 0),
            "duplicate basenames page independently");
        const auto hit = result_hit(page, 0);
        require(text(hit.ipath).empty() && text(hit.mime_type) == "text/plain" &&
            text(hit.url).ends_with("/same.txt") && text(hit.passage).find("cardinalquartz") != std::string_view::npos,
            "plain hit carries URL, MIME and matched passage");
        duplicate_urls.emplace(text(hit.url));
        write_row(rows, "duplicates", hit);
    }
    require(duplicate_urls.size() == 2, "duplicate basenames have distinct URLs");
    require(planb_search_content_results_count(query(content, "cardinalquartz", PLANB_SEARCH_CONTENT_LITERAL,
        2, 1).get(), nullptr) == 0, "page beyond last hit");
    require(planb_search_content_results_count(query(content, "unselectedmarigold").get(), nullptr) == 0 &&
        planb_search_content_results_count(query(isolated, "unselectedmarigold").get(), nullptr) == 1,
        "untouched files and independently indexed profile stay isolated");

    const auto single = [&](std::string_view label, std::string_view term, uint32_t mode = PLANB_SEARCH_CONTENT_LITERAL,
                            uint32_t location = 0) {
        auto page = query(content, term, mode, 0, PLANB_SEARCH_CONTENT_PAGE_MAX, location);
        require(planb_search_content_results_count(page.get(), nullptr) == 1, "exactly one matching member");
        write_row(rows, label, result_hit(page, 0));
        return page;
    };
    const auto unicode = single("unicode", "caf\xc3\xa9raindrop");
    require(text(result_hit(unicode, 0).url).ends_with("/caf\xc3\xa9.txt"), "lossless UTF-8 URL");
    const auto literal = query(content, "\"lark quokka\"");
    require(planb_search_content_results_count(literal.get(), nullptr) == 2, "literal quotes are punctuation");
    for (size_t i = 0; i < 2; ++i)
        write_row(rows, "literal-quotes", result_hit(literal, i));
    single("raw-quotes", "\"lark quokka\"", PLANB_SEARCH_CONTENT_RECOLL_SYNTAX);
    require(planb_search_content_results_count(query(content, "title:titlecitrine").get(), nullptr) == 0,
        "literal title prefix cannot invoke field syntax");
    const auto metadata = single("metadata", "title:titlecitrine", PLANB_SEARCH_CONTENT_RECOLL_SYNTAX);
    require(text(result_hit(metadata, 0).title) == "titlecitrine", "typed title metadata");

    const auto attachment = single("attachment", "pdfattachocelot");
    const auto member = result_hit(attachment, 0);
    require(text(member.url).ends_with("/text.pdf") && text(member.ipath) == "pdf-member.txt" &&
        text(member.mime_type) == "text/plain", "attachment-only query keeps member identity and MIME");
    const auto pdf = single("pdf-body", "pdfbodylantern");
    const auto pdf_hit = result_hit(pdf, 0);
    require(text(pdf_hit.ipath).empty() && text(pdf_hit.mime_type) == "application/pdf" &&
        pdf_hit.location_kind == PLANB_SEARCH_CONTENT_LOCATION_UNKNOWN && pdf_hit.location == 0 &&
        text(pdf_hit.passage).find("pdfbodylantern") != std::string_view::npos, "one-page PDF passage with unknown location");
    const auto multipage = single("pdf-page", "multipagecinnabar");
    const auto located = result_hit(multipage, 0);
    require(text(located.ipath).empty() && text(located.mime_type) == "application/pdf" &&
        located.location_kind == PLANB_SEARCH_CONTENT_LOCATION_PAGE && located.location > 0 &&
        text(located.passage).find("multipagecinnabar") != std::string_view::npos, "multi-page PDF has a Recoll page location");
    const auto line = single("pdf-line", "multipagecinnabar", PLANB_SEARCH_CONTENT_LITERAL,
        PLANB_SEARCH_CONTENT_LOCATION_LINE);
    const auto line_hit = result_hit(line, 0);
    require(line_hit.location_kind == PLANB_SEARCH_CONTENT_LOCATION_LINE && line_hit.location > 0 &&
        text(line_hit.passage).find("multipagecinnabar") != std::string_view::npos, "PDF has a Recoll line location");
    const auto nested = single("nested", "zipmarmalade");
    const auto nested_hit = result_hit(nested, 0);
    require(text(nested_hit.url).ends_with("/outer.zip") && text(nested_hit.ipath).find("inner.zip") != std::string_view::npos &&
        text(nested_hit.ipath).find("first/entry.txt") != std::string_view::npos && text(nested_hit.mime_type) == "text/plain",
        "nested ZIP keeps the full member path");

    content.reset();
    require(text(result_hit(attachment, 0).ipath) == "pdf-member.txt", "results outlive the content profile");
}
#endif

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
    if (argc == 3 && std::wstring_view(argv[1]) == L"retrieval") {
        retrieval(fs::path(argv[2]));
        return 0;
    }
    if (argc == 2 && std::wstring_view(argv[1]) == L"protocol") {
        protocol();
        return 0;
    }
    if (argc == 2) {
        native(fs::path(argv[1]));
        return 0;
    }
    contract();
}
#else
int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "protocol") {
        protocol();
        return 0;
    }
    contract();
}
#endif
