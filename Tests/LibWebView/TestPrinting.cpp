/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "HeadlessTest.h"
#include <AK/JsonValue.h>
#include <AK/LexicalPath.h>
#include <AK/String.h>
#include <AK/Utf16String.h>
#include <LibCore/EventLoop.h>
#include <LibGfx/SystemTheme.h>
#include <LibTest/TestCase.h>
#include <LibWebView/HeadlessWebView.h>
#include <LibWebView/Utilities.h>

namespace {

struct PrintedDocument {
    String title;
    Optional<ByteBuffer> pdf;
};

size_t page_count(ByteBuffer const& pdf)
{
    return StringView { pdf.bytes() }.count("/Type /Page\n"sv);
}

}

TEST_CASE(pages_print_for_the_user_and_for_scripts_one_document_at_a_time)
{
    Test::HeadlessTestEnvironment environment { "TestPrinting"sv };
    Array arguments { "--temporary-profile"sv };
    auto app = TRY_OR_FAIL(environment.create_application(arguments));

    auto theme_path = LexicalPath::join(WebView::s_ladybird_resource_root, "themes"sv, "Default.ini"sv);
    auto theme = TRY_OR_FAIL(Gfx::load_system_theme(theme_path.string()));
    auto view = WebView::HeadlessWebView::create(move(theme), { 800, 600 });

    size_t loads_finished = 0;
    view->on_load_finish = [&](auto const&) { ++loads_finished; };
    Core::EventLoop::current().spin_until([&] { return loads_finished >= 1; });

    // The events of the printing steps, and whether the page matched print media while it fired them.
    view->load_html(R"html(<!DOCTYPE html>
<title>Printed page</title>
<style>body { margin: 0; } div { height: 2000px; }</style>
<div></div>
<script>
    var events = [];
    addEventListener("beforeprint", () => events.push(`beforeprint ${matchMedia("print").matches}`));
    addEventListener("afterprint", () => events.push(`afterprint ${matchMedia("print").matches}`));
</script>)html"sv);
    Core::EventLoop::current().spin_until([&] { return loads_finished >= 2; });

    auto evaluate = [&](StringView source) {
        Optional<JsonValue> result;
        view->on_request_alert = [&](Utf16String const& value) {
            result = MUST(JsonValue::from_string(value.to_utf8()));
            view->alert_closed();
        };
        view->run_javascript(MUST(String::formatted("alert(JSON.stringify(({}) ?? null))", source)));
        Core::EventLoop::current().spin_until([&] { return result.has_value(); });
        view->on_request_alert = nullptr;
        return result.release_value();
    };

    Vector<PrintedDocument> printed;
    view->on_print_document = [&](String const& title, Optional<Core::AnonymousBuffer> const& pdf) {
        Optional<ByteBuffer> copy;
        if (pdf.has_value())
            copy = MUST(ByteBuffer::copy(pdf->bytes()));
        printed.append({ title, move(copy) });
    };

    // The user prints the page, which lays it out on three US Letter pages for the user agent's 1cm margins.
    view->print();
    Core::EventLoop::current().spin_until([&] { return printed.size() == 1; });
    EXPECT_EQ(printed[0].title, "Printed page"sv);
    VERIFY(printed[0].pdf.has_value());
    EXPECT(StringView { printed[0].pdf->bytes() }.starts_with("%PDF-"sv));
    EXPECT_EQ(page_count(*printed[0].pdf), 3u);
    EXPECT_EQ(evaluate("events.join()"sv).as_string(), "beforeprint false,afterprint false"sv);

    // While the user still has that document, neither the page's scripts nor the user print another.
    // NB: A document the page printed would reach the view before the alert that follows it.
    EXPECT_EQ(evaluate("print(), events.length"sv).as_integer<u32>(), 2u);
    view->print();
    EXPECT_EQ(evaluate("events.length"sv).as_integer<u32>(), 2u);
    EXPECT_EQ(printed.size(), 1u);

    // Once the user is done with it, a script prints the page again, of which the page is laid out for the screen
    // afterwards.
    view->print_document_closed();
    EXPECT_EQ(evaluate("print(), [events.length, innerWidth, matchMedia('print').matches]"sv).serialized(), "[4,800,false]"sv);
    EXPECT_EQ(printed.size(), 2u);
    VERIFY(printed[1].pdf.has_value());
    EXPECT_EQ(page_count(*printed[1].pdf), 3u);
}

TEST_CASE(a_print_from_the_printing_steps_prints_nothing_more)
{
    Test::HeadlessTestEnvironment environment { "TestPrinting"sv };
    Array arguments { "--temporary-profile"sv };
    auto app = TRY_OR_FAIL(environment.create_application(arguments));

    auto theme_path = LexicalPath::join(WebView::s_ladybird_resource_root, "themes"sv, "Default.ini"sv);
    auto theme = TRY_OR_FAIL(Gfx::load_system_theme(theme_path.string()));
    auto view = WebView::HeadlessWebView::create(move(theme), { 800, 600 });

    size_t loads_finished = 0;
    view->on_load_finish = [&](auto const&) { ++loads_finished; };
    Core::EventLoop::current().spin_until([&] { return loads_finished >= 1; });

    size_t printed = 0;
    view->on_print_document = [&](auto const&, auto) {
        ++printed;
        view->print_document_closed();
    };

    Optional<Utf16String> title;
    view->on_title_change = [&](Utf16String const& new_title) { title = new_title; };
    view->load_html(R"html(<!DOCTYPE html>
<script>
    var events = [];
    addEventListener("beforeprint", () => { events.push("beforeprint"); print(); });
    addEventListener("afterprint", () => {
        events.push("afterprint");
        print();
        setTimeout(() => document.title = events.join());
    });
    // NB: The page prints once it has loaded.
    print();
</script>)html"sv);
    Core::EventLoop::current().spin_until([&] { return title.has_value() && title->to_utf8().contains("print"sv); });
    EXPECT_EQ(*title, "beforeprint,afterprint"sv);
    EXPECT_EQ(printed, 1u);
}

TEST_CASE(pages_print_on_the_paper_the_user_sets_up)
{
    Test::HeadlessTestEnvironment environment { "TestPrinting"sv };
    Array arguments { "--temporary-profile"sv };
    auto app = TRY_OR_FAIL(environment.create_application(arguments));

    auto theme_path = LexicalPath::join(WebView::s_ladybird_resource_root, "themes"sv, "Default.ini"sv);
    auto theme = TRY_OR_FAIL(Gfx::load_system_theme(theme_path.string()));
    auto view = WebView::HeadlessWebView::create(move(theme), { 800, 600 });

    size_t loads_finished = 0;
    view->on_load_finish = [&](auto const&) { ++loads_finished; };
    Core::EventLoop::current().spin_until([&] { return loads_finished >= 1; });

    view->load_html(R"html(<!DOCTYPE html>
<title>Printed page</title>
<style>body { margin: 0; } div { height: 2000px; }</style>
<div></div>
<script>
    var events = [];
    addEventListener("beforeprint", () => events.push("beforeprint"));
    addEventListener("afterprint", () => events.push("afterprint"));
</script>)html"sv);
    Core::EventLoop::current().spin_until([&] { return loads_finished >= 2; });

    auto evaluate = [&](StringView source) {
        Optional<JsonValue> result;
        view->on_request_alert = [&](Utf16String const& value) {
            result = MUST(JsonValue::from_string(value.to_utf8()));
            view->alert_closed();
        };
        view->run_javascript(MUST(String::formatted("alert(JSON.stringify(({}) ?? null))", source)));
        Core::EventLoop::current().spin_until([&] { return result.has_value(); });
        view->on_request_alert = nullptr;
        return result.release_value();
    };

    Vector<ByteBuffer> printed;
    view->on_print_document = [&](String const&, Optional<Core::AnonymousBuffer> const& pdf) {
        VERIFY(pdf.has_value());
        printed.append(MUST(ByteBuffer::copy(pdf->bytes())));
        view->print_document_closed();
    };

    // The user sets up landscape A5 paper with 1cm margins, whose page area is about 484px tall, so 2000px of content
    // takes five pages of it rather than the three of US Letter.
    size_t page_setup_requests = 0;
    Optional<Web::PageSetup> answer = Web::PageSetup { .width = 210, .height = 148, .margin_top = 10, .margin_right = 10, .margin_bottom = 10, .margin_left = 10 };
    view->on_request_page_setup = [&] {
        ++page_setup_requests;
        view->page_setup_closed(answer);
    };

    view->print();
    Core::EventLoop::current().spin_until([&] { return printed.size() == 1; });
    EXPECT_EQ(page_setup_requests, 1u);
    EXPECT_EQ(page_count(printed[0]), 5u);

    // The page also asks before a script prints.
    EXPECT_EQ(evaluate("print(), events.join()"sv).as_string(), "beforeprint,afterprint,beforeprint,afterprint"sv);
    EXPECT_EQ(page_setup_requests, 2u);
    EXPECT_EQ(printed.size(), 2u);
    EXPECT_EQ(page_count(printed[1]), 5u);

    // A user who cancels prints nothing, though the printing steps still fire their events, and may print later.
    answer = {};
    EXPECT_EQ(evaluate("print(), events.length"sv).as_integer<u32>(), 6u);
    EXPECT_EQ(page_setup_requests, 3u);
    EXPECT_EQ(printed.size(), 2u);

    answer = Web::PageSetup::user_agent_default();
    EXPECT_EQ(evaluate("print(), events.length"sv).as_integer<u32>(), 8u);
    EXPECT_EQ(printed.size(), 3u);
    EXPECT_EQ(page_count(printed[2]), 3u);
}
