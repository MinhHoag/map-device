"""Compile the actual task modules against fake hardware and a local cJSON checkout."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--cjson-dir', required=True, type=Path, help='Directory containing upstream cJSON.c and cJSON.h')
parser.add_argument('--muse-sdk', type=Path, help='Also test chat messages against this Muse gadget SDK checkout')
args = parser.parse_args()
root = Path(__file__).resolve().parents[1]
compiler = shutil.which('g++')
if not compiler:
    parser.error('g++ is required')
with tempfile.TemporaryDirectory(prefix='map-tests-') as directory:
    output = Path(directory) / 'test_sync.exe'
    subprocess.run([compiler, '-std=c++11', '-Wall', '-Wextra',
                    '-I' + str(root / 'tests/fakes'), '-I' + str(root / 'src'),
                    '-I' + str(args.cjson_dir), str(root / 'tests/test_sync.cpp'),
                    str(args.cjson_dir / 'cJSON.c'), '-o', str(output)], check=True)
    subprocess.run([str(output)], check=True)
    calendar_output = Path(directory) / 'test_calendar_tasks.exe'
    subprocess.run([compiler, '-std=c++11', '-Wall', '-Wextra',
                    '-I' + str(root / 'tests/fakes'), '-I' + str(root / 'src'),
                    '-I' + str(args.cjson_dir), str(root / 'tests/test_calendar_tasks.cpp'),
                    str(args.cjson_dir / 'cJSON.c'), '-o', str(calendar_output)], check=True)
    subprocess.run([str(calendar_output)], check=True)
    speech_output = Path(directory) / 'test_speech.exe'
    subprocess.run([compiler, '-std=c++11', '-Wall', '-Wextra',
                    '-I' + str(root / 'tests/fakes'), '-I' + str(root / 'src'),
                    str(root / 'tests/test_speech.cpp'), '-o', str(speech_output)], check=True)
    subprocess.run([str(speech_output)], check=True)
    wake_output = Path(directory) / 'test_wake.exe'
    subprocess.run([compiler, '-std=c++11', '-Wall', '-Wextra',
                    '-I' + str(root / 'tests/fakes'), '-I' + str(root / 'src'),
                    str(root / 'tests/test_wake.cpp'), '-o', str(wake_output)], check=True)
    subprocess.run([str(wake_output)], check=True)
    if args.muse_sdk:
        codec = args.muse_sdk / 'esp32/components/noise_core'
        muse_output = Path(directory) / 'test_muse_chat.exe'
        subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra',
                        '-I' + str(root / 'src'), '-I' + str(args.cjson_dir),
                        '-I' + str(args.muse_sdk / 'protocols'), '-I' + str(codec / 'include'),
                        str(root / 'tests/test_muse_chat.cpp'), str(codec / 'src/ServiceCodec.cpp'),
                        str(codec / 'src/Status.cpp'), str(args.cjson_dir / 'cJSON.c'),
                        '-o', str(muse_output)], check=True)
        subprocess.run([str(muse_output)], check=True)
