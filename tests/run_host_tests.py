"""Compile the actual task modules against fake hardware and a local cJSON checkout."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--cjson-dir', required=True, type=Path, help='Directory containing upstream cJSON.c and cJSON.h')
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
