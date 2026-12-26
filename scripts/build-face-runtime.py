"""Build the ncnn layers used by the two camera graphs. Never fetch dependencies."""
import argparse
from pathlib import Path
import re
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument('source', type=Path)
parser.add_argument('build', type=Path)
parser.add_argument('--vulkan', action='store_true')
parser.add_argument('--system-glslang', action='store_true')
parser.add_argument('--jobs', default='4')
args = parser.parse_args()
keep = set('input convolution convolutiondepthwise pooling padding relu prelu binaryop split '
           'packing cast flatten reshape crop innerproduct sigmoid gemm matmul clip eltwise'.split())
layers = re.findall(r'^ncnn_add_layer\((\w+)', (args.source/'src/CMakeLists.txt').read_text(),re.M)
flags = ['-DWITH_LAYER_'+x.lower()+'=OFF' for x in layers if x.lower() not in keep]
off = 'OPENMP BUILD_TOOLS BUILD_EXAMPLES BUILD_BENCHMARK BUILD_TESTS INT8 BF16 AVX512 AVXVNNI FMA4 AVXNECONVERT PIXEL_DRAWING'
flags.extend('-DNCNN_'+x+'=OFF' for x in off.split())
if sys.platform == "win32":
    flags.append("-DNCNN_BUILD_WITH_STATIC_CRT=ON")
if args.vulkan:
    flags.append('-DNCNN_VULKAN=ON')
if args.system_glslang:
    flags.append('-DNCNN_SYSTEM_GLSLANG=ON')
subprocess.run(['cmake','-S',args.source,'-B',args.build,'-DCMAKE_BUILD_TYPE=Release',
                '-DCMAKE_POSITION_INDEPENDENT_CODE=ON', '-DCMAKE_INSTALL_PREFIX='+str(args.build.resolve()/'dist'),
                *flags], check=True)
subprocess.run(['cmake','--build',args.build,'--config','Release','--target','install','-j',args.jobs],check=True)
