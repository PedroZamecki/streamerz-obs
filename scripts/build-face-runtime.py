"""Build only the ncnn layers the face graphs use, for the processor. Never fetches anything."""
import argparse
from pathlib import Path
import re
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument('source', type=Path)
parser.add_argument('build', type=Path)
parser.add_argument('--jobs', default='4')
# What is left is for CMake, as a toolchain file.
args, more = parser.parse_known_args()
keep = set('input convolution convolutiondepthwise pooling padding relu prelu binaryop split '
           'packing cast flatten innerproduct gemm permute layernorm memorydata concat'.split())
layers = re.findall(r'^ncnn_add_layer\((\w+)', (args.source/'src/CMakeLists.txt').read_text(),re.M)
flags = ['-DWITH_LAYER_'+x.lower()+'=OFF' for x in layers if x.lower() not in keep]
off = 'OPENMP BUILD_TOOLS BUILD_EXAMPLES BUILD_BENCHMARK BUILD_TESTS INT8 BF16 AVX512 AVXVNNI FMA4 AVXNECONVERT PIXEL_DRAWING'
flags.extend('-DNCNN_'+x+'=OFF' for x in off.split())
if sys.platform == 'win32' or any('TOOLCHAIN' in x for x in more):
    flags.append('-DNCNN_BUILD_WITH_STATIC_CRT=ON')
subprocess.run(['cmake','-S',args.source,'-B',args.build,'-DCMAKE_BUILD_TYPE=Release',
                '-DCMAKE_POSITION_INDEPENDENT_CODE=ON', '-DCMAKE_INSTALL_PREFIX='+str(args.build.resolve()/'dist'),
                *flags, *more], check=True)
subprocess.run(['cmake','--build',args.build,'--config','Release','--target','install','-j',args.jobs],check=True)
