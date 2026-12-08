#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

import argparse
import base64
import re
import runpy
import subprocess
import tempfile
import urllib.parse

from pathlib import Path

helpers = runpy.run_path(str(Path(__file__).with_name("test-webdriver-delete-session.py")))

# A document 3000px tall, which @page rules would print on pages of their own size, were WebDriver not to choose it.
PAGE = """<!doctype html>
<title>Printed by WebDriver</title>
<style>
@page { size: 100px 100px; margin: 0; }
body { margin: 0; }
div { height: 3000px; }
</style>
<div></div>
"""


def page_count(pdf):
    return pdf.count(b"/Type /Page\n")


def page_sizes(pdf):
    return {tuple(float(value) for value in box.split()) for box in re.findall(rb"/MediaBox \[([^\]]*)\]", pdf)}


# Print Page prints the page on the paper it is given, rather than on that of its @page rules, of which the content is
# zoomed by the scale, and leaves out the pages that are not in the page ranges.
def run_test(webdriver_binary):
    with tempfile.TemporaryDirectory() as directory:
        process, port = helpers["launch_webdriver"](webdriver_binary, "--headless", "--profile-path", directory)
        session = None
        try:
            session = helpers["create_session"](port)

            def command(path, body):
                return helpers["request"](port, "POST", f"/session/{session}/{path}", body)

            def print_page(parameters):
                status, payload, raw = command("print", parameters)
                assert status == 200, f"Print Page with {parameters} failed: {raw}"
                pdf = base64.b64decode(payload["value"])
                assert pdf.startswith(b"%PDF-"), f"Print Page with {parameters} did not give a PDF"
                return pdf

            def expect_invalid_argument(parameters):
                status, payload, raw = command("print", parameters)
                assert status == 400 and payload["value"]["error"] == "invalid argument", (
                    f"Print Page with {parameters} gave {raw}"
                )

            status, _, raw = command("url", {"url": "data:text/html," + urllib.parse.quote(PAGE)})
            assert status == 200, raw

            # US Letter, with margins of 1cm, has a page area 980.4px tall, of which the document fills 4.
            letter = print_page({})
            assert page_sizes(letter) == {(0, 0, 612, 792)}, f"US Letter pages are {page_sizes(letter)}"
            assert page_count(letter) == 4, f"The document printed on {page_count(letter)} US Letter pages"

            landscape = print_page({"orientation": "landscape"})
            assert page_sizes(landscape) == {(0, 0, 792, 612)}, f"Landscape pages are {page_sizes(landscape)}"
            assert page_count(landscape) == 5, f"The document printed on {page_count(landscape)} landscape pages"

            # A page 10cm on a side without margins is 378px, so the document fills 8.
            square = print_page({"page": {"width": 10, "height": 10}, "margin": {"top": 0, "right": 0, "bottom": 0, "left": 0}})
            assert page_sizes(square) == {(0, 0, 283, 283)}, f"Square pages are {page_sizes(square)}"
            assert page_count(square) == 8, f"The document printed on {page_count(square)} square pages"

            # The content zoomed out to half its size fills half as many pages, and zoomed in to twice its size twice
            # as many.
            assert page_count(print_page({"scale": 0.5})) == 2
            assert page_count(print_page({"scale": 2})) == 7

            assert page_count(print_page({"pageRanges": [1, "3-4"]})) == 3
            assert page_count(print_page({"pageRanges": ["-2"]})) == 2
            assert page_count(print_page({"pageRanges": ["2-"]})) == 3
            assert page_count(print_page({"pageRanges": [" 4 ", "4"]})) == 1

            for parameters in [
                {"orientation": "upright"},
                {"scale": 0.05},
                {"scale": "1"},
                {"background": 1},
                {"page": {"width": 0.01}},
                {"page": []},
                {"margin": {"left": -1}},
                {"page": {"width": 1}, "margin": {"left": 1}},
                {"shrinkToFit": None},
                {"pageRanges": "1"},
                {"pageRanges": [-1]},
                {"pageRanges": [1.5]},
                {"pageRanges": ["3-2"]},
                {"pageRanges": ["1-2-3"]},
                {"pageRanges": ["one"]},
                {"pageRanges": [""]},
                {"pageRanges": [5]},
            ]:
                expect_invalid_argument(parameters)
            print("PASS: Print Page prints the page on the paper and the page ranges it is given")
        finally:
            try:
                if session is not None:
                    helpers["request"](port, "DELETE", f"/session/{session}")
            finally:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("webdriver_binary")
    run_test(parser.parse_args().webdriver_binary)
