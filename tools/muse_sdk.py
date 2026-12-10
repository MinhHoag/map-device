"""Build the portable Muse protocol sources from the adjacent SDK checkout."""
import base64
import os
import re
from pathlib import Path

Import("env")

project = Path(env.subst("$PROJECT_DIR"))
sdk = Path(os.environ.get("MUSE_GADGET_SDK", project.parent / "muse-ai-pal-gadget"))
setup = sdk / "portable/mg_link_setup"
session = sdk / "portable/mg_device_session"
codec = sdk / "esp32/components/noise_core"
if not (session / "src/mg_device_session.c").is_file():
    raise RuntimeError("Set MUSE_GADGET_SDK to the Muse gadget SDK checkout (see README).")

# Keep the token out of compiler arguments, logs and tracked files.
token_file = sdk / ".sdk-token"
token = token_file.read_text(encoding="utf-8-sig").strip() if token_file.exists() else ""
if token_file.exists() and not re.fullmatch(r"mgst_[A-Za-z0-9_-]{43}", token):
    raise RuntimeError("Invalid Muse SDK token in the local .sdk-token file.")
if token and base64.urlsafe_b64encode(base64.urlsafe_b64decode(token[5:] + "=")).decode().rstrip("=") != token[5:]:
    raise RuntimeError("Copy the complete Muse SDK token into the local .sdk-token file.")
private_dir = Path(env.subst("$BUILD_DIR")) / "private"
private_dir.mkdir(parents=True, exist_ok=True)
header = private_dir / "muse_build_token.h"
contents = '#define MAP_MUSE_SDK_TOKEN "' + token + '"\n'
if not header.exists() or header.read_text() != contents:
    header.write_text(contents)
env.Append(CPPPATH=[str(private_dir)])

env.Append(CPPPATH=[str(path) for path in (
    setup / "include", setup / "src", session / "include",
    sdk / "protocols", codec / "include",
)])
for name, directory, files in (
    ("link", setup, ("mg_link_setup.c", "mg_token_proof.c", "mgls_util.c",
                     "crypto/mgls_crypto_builtin.c", "crypto/mgls_uecc.c")),
    ("session", session, ("mg_device_session.c", "mg_session_seal.c")),
    ("codec", codec, ("ServiceCodec.cpp", "Status.cpp")),
):
    env.BuildSources("$BUILD_DIR/muse/" + name, str(directory / "src"),
                     src_filter=["+<" + file + ">" for file in files])
