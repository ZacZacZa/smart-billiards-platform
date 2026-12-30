#!/usr/bin/env python3
"""Reapply pool-table formatting to the Smart Billiards Software Manual Google Doc.

publish-to-drive writes plain Docs formatting (and wipes styling on --update).
This script re-applies the branded look via the Docs API.

Palette (pool theme, matches the web app):
  accent  #14532D  title + sub-header text (deep felt green)
  band    #0D2818  section-header text + table header row background
  text    #1A2B1F  body + table cell text
  border  #C9D6CC  table borders
  zebra   #F0F6F1  alternating table rows
  amber   #B45309  H2 bottom rule accent is band; amber reserved

Usage: python3 scripts/apply_manual_branding.py [DOC_ID]
"""

import json
import subprocess
import sys
import urllib.error
import urllib.request

DOC_ID = sys.argv[1] if len(sys.argv) > 1 else "1CATPZGwWKJxvgePnAOJxuKHfMQeqAvYc3taxKXd_ynU"
API = f"https://docs.googleapis.com/v1/documents/{DOC_ID}"
CHUNK = 400


def _rgb(hex_color: str) -> dict:
    h = hex_color.lstrip("#")
    return dict(color=dict(rgbColor=dict(
        red=int(h[0:2], 16) / 255, green=int(h[2:4], 16) / 255, blue=int(h[4:6], 16) / 255
    )))


ACCENT = _rgb("#14532D")
BAND = _rgb("#0D2818")
TEXT = _rgb("#1A2B1F")
BORDER = _rgb("#C9D6CC")
ZEBRA = _rgb("#F0F6F1")
WHITE = _rgb("#FFFFFF")


def token() -> str:
    r = subprocess.run(["gcloud", "auth", "print-access-token"], capture_output=True, text=True, timeout=15)
    if r.returncode != 0:
        sys.exit("Not authenticated. Run: gcloud auth login --update-adc --enable-gdrive-access")
    return r.stdout.strip()


def call(url: str, tok: str, method: str = "GET", body: dict | None = None) -> dict:
    req = urllib.request.Request(url, method=method)
    req.add_header("Authorization", f"Bearer {tok}")
    data = json.dumps(body).encode() if body else None
    if data:
        req.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(req, data=data) as resp:
            return json.load(resp)
    except urllib.error.HTTPError as e:
        detail = e.read().decode()[:800]
        sys.exit(f"Docs API {e.code} on {method} {url}:\n{detail}")


def _all_content_blocks(doc: dict) -> list:
    if doc.get("tabs"):
        blocks = []
        for tab in doc["tabs"]:
            blocks.extend(tab.get("documentTab", {}).get("body", {}).get("content", []))
        return blocks
    return doc.get("body", {}).get("content", [])


def collect(doc: dict) -> tuple[dict, int]:
    headings = {"HEADING_1": [], "HEADING_2": [], "HEADING_3": []}
    n_tables = 0
    for el in _all_content_blocks(doc):
        if "paragraph" in el:
            style = el["paragraph"].get("paragraphStyle", {}).get("namedStyleType", "")
            if style in headings:
                headings[style].append((el["startIndex"], el["endIndex"]))
        elif "table" in el:
            n_tables += 1
    return headings, n_tables


def _cell_text_range(cell: dict) -> dict:
    s = cell["content"][0]["startIndex"]
    e = cell["content"][-1]["endIndex"]
    return dict(startIndex=s, endIndex=max(e - 1, s))


def build_requests(doc: dict) -> tuple[list[dict], dict, int]:
    headings, n_tables = collect(doc)
    reqs: list[dict] = []

    doc_end = _all_content_blocks(doc)[-1].get("endIndex", 2) if _all_content_blocks(doc) else 2
    reqs.append(dict(updateTextStyle=dict(
        range=dict(startIndex=1, endIndex=doc_end - 1),
        textStyle=dict(foregroundColor=TEXT, fontSize=dict(magnitude=10.5, unit="PT")),
        fields="foregroundColor,fontSize",
    )))

    # Title (HEADING_1): 26pt bold deep felt green.
    for s, e in headings["HEADING_1"]:
        reqs.append(dict(updateTextStyle=dict(
            range=dict(startIndex=s, endIndex=e - 1),
            textStyle=dict(foregroundColor=ACCENT, bold=True, fontSize=dict(magnitude=26, unit="PT")),
            fields="foregroundColor,bold,fontSize",
        )))

    # Section headers (HEADING_2): 16pt bold, spacing, felt-green bottom rule.
    for s, e in headings["HEADING_2"]:
        reqs.append(dict(updateTextStyle=dict(
            range=dict(startIndex=s, endIndex=e - 1),
            textStyle=dict(foregroundColor=BAND, bold=True, fontSize=dict(magnitude=16, unit="PT")),
            fields="foregroundColor,bold,fontSize",
        )))
        reqs.append(dict(updateParagraphStyle=dict(
            range=dict(startIndex=s, endIndex=e),
            paragraphStyle=dict(
                spaceAbove=dict(magnitude=16, unit="PT"),
                spaceBelow=dict(magnitude=8, unit="PT"),
                borderBottom=dict(
                    color=ACCENT,
                    width=dict(magnitude=2, unit="PT"),
                    padding=dict(magnitude=3, unit="PT"),
                    dashStyle="SOLID",
                ),
            ),
            fields="spaceAbove,spaceBelow,borderBottom",
        )))

    # Sub-headers (HEADING_3): 13pt bold felt green, slight spacing.
    for s, e in headings["HEADING_3"]:
        reqs.append(dict(updateTextStyle=dict(
            range=dict(startIndex=s, endIndex=e - 1),
            textStyle=dict(foregroundColor=ACCENT, bold=True, fontSize=dict(magnitude=13, unit="PT")),
            fields="foregroundColor,bold,fontSize",
        )))
        reqs.append(dict(updateParagraphStyle=dict(
            range=dict(startIndex=s, endIndex=e),
            paragraphStyle=dict(spaceAbove=dict(magnitude=10, unit="PT")),
            fields="spaceAbove",
        )))

    # Tables: felt-green header row (white bold), zebra rows, soft borders.
    for el in _all_content_blocks(doc):
        if "table" not in el:
            continue
        table_loc = dict(tableStartLocation=dict(index=el["startIndex"]))
        for r, row in enumerate(el["table"]["tableRows"]):
            for c, cell in enumerate(row["tableCells"]):
                rng = dict(
                    rowSpan=1, columnSpan=1,
                    tableCellLocation=dict(**table_loc, rowIndex=r, columnIndex=c),
                )
                if r == 0:
                    reqs.append(dict(updateTableCellStyle=dict(
                        tableCellStyle=dict(backgroundColor=BAND),
                        fields="backgroundColor",
                        tableRange=rng,
                    )))
                elif r % 2 == 0:
                    reqs.append(dict(updateTableCellStyle=dict(
                        tableCellStyle=dict(backgroundColor=ZEBRA),
                        fields="backgroundColor",
                        tableRange=rng,
                    )))
                reqs.append(dict(updateTableCellStyle=dict(
                    tableCellStyle=dict(
                        borderLeft=dict(color=BORDER, width=dict(magnitude=1, unit="PT"), dashStyle="SOLID"),
                        borderRight=dict(color=BORDER, width=dict(magnitude=1, unit="PT"), dashStyle="SOLID"),
                        borderTop=dict(color=BORDER, width=dict(magnitude=1, unit="PT"), dashStyle="SOLID"),
                        borderBottom=dict(color=BORDER, width=dict(magnitude=1, unit="PT"), dashStyle="SOLID"),
                    ),
                    fields="borderLeft,borderRight,borderTop,borderBottom",
                    tableRange=rng,
                )))
                if r == 0:
                    text_style = dict(foregroundColor=WHITE, bold=True, fontSize=dict(magnitude=10, unit="PT"))
                    fields = "foregroundColor,bold,fontSize"
                else:
                    text_style = dict(fontSize=dict(magnitude=10, unit="PT"))
                    fields = "fontSize"
                reqs.append(dict(updateTextStyle=dict(
                    range=_cell_text_range(cell), textStyle=text_style, fields=fields
                )))

    return reqs, headings, n_tables


def main() -> None:
    tok = token()
    doc = call(f"{API}?includeTabsContent=true", tok)
    reqs, headings, n_tables = build_requests(doc)

    total = 0
    for i in range(0, len(reqs), CHUNK):
        call(f"{API}:batchUpdate", tok, "POST", dict(requests=reqs[i:i + CHUNK]))
        total += len(reqs[i:i + CHUNK])

    print(f"Applied {total} styling requests — "
          f"H1={len(headings['HEADING_1'])}, H2={len(headings['HEADING_2'])}, "
          f"H3={len(headings['HEADING_3'])}, tables={n_tables}")


if __name__ == "__main__":
    main()
