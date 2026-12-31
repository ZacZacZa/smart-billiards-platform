#!/usr/bin/env python3
"""Upload the built site/ to Neocities via their API, in small batches.

Usage (run from the repo root):
  NEOCITIES_API_KEY="your-key" python3 -I deploy/neocities_upload.py [remote-subdir]

Get the key: Neocities dashboard -> Settings -> API key.
Optional arg: remote subfolder (e.g. "game") so the app ends up at /game/.
Already-uploaded identical files are skipped by Neocities automatically.
"""
import os, sys, time, uuid, urllib.request, urllib.error

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SITE = os.path.join(ROOT, "site")
API = "https://neocities.org/api/upload"
BATCH = 15          # files per request
RETRIES = 3

def main():
    key = os.environ.get("NEOCITIES_API_KEY")
    if not key:
        sys.exit("Set NEOCITIES_API_KEY first (dashboard -> Settings -> API key)")
    sub = sys.argv[1].strip("/") if len(sys.argv) > 1 else ""
    if sub and (sub.startswith("/") or ".." in sub):
        sys.exit("Bad remote subfolder")

    rels = []
    for dirpath, dirnames, filenames in os.walk(SITE):
        dirnames[:] = [d for d in dirnames if d != ".DS_Store"]
        for fn in sorted(filenames):
            if fn.startswith("."):
                continue
            rel = os.path.relpath(os.path.join(dirpath, fn), SITE)
            rels.append(rel)
    rels.sort()
    print(f"{len(rels)} files to upload" + (f" to /{sub}/" if sub else " to site root"))

    boundary = "----" + uuid.uuid4().hex
    sent = failed = 0
    for i in range(0, len(rels), BATCH):
        chunk = rels[i:i + BATCH]
        body = b""
        for rel in chunk:
            remote = (sub + "/" + rel) if sub else rel
            body += (f"--{boundary}\r\n"
                     f'Content-Disposition: form-data; name="{remote}"; filename="{os.path.basename(rel)}"\r\n'
                     f"Content-Type: application/octet-stream\r\n\r\n").encode()
            with open(os.path.join(SITE, rel), "rb") as f:
                body += f.read()
            body += b"\r\n"
        body += f"--{boundary}--\r\n".encode()

        ok = False
        for attempt in range(1, RETRIES + 1):
            req = urllib.request.Request(
                API, data=body, method="POST",
                headers={
                    "Authorization": f"Bearer {key}",
                    "Content-Type": f"multipart/form-data; boundary={boundary}",
                })
            try:
                with urllib.request.urlopen(req, timeout=120) as r:
                    ok = r.status == 200
                    break
            except urllib.error.HTTPError as e:
                print(f"  HTTP {e.code} on batch {i//BATCH + 1} (attempt {attempt}): {e.read()[:200]}")
            except Exception as e:
                print(f"  error on batch {i//BATCH + 1} (attempt {attempt}): {e}")
            time.sleep(2 * attempt)
        if ok:
            sent += len(chunk)
        else:
            failed += len(chunk)
            for rel in chunk:
                print(f"  FAILED: {rel}")
        done = i + len(chunk)
        print(f"  {done}/{len(rels)} done ({sent} ok, {failed} failed)")

    print(f"\nDone: {sent} uploaded, {failed} failed. Re-run to retry failures.")
    sys.exit(1 if failed else 0)

if __name__ == "__main__":
    main()
