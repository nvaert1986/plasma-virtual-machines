# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
import re,sys,subprocess,os
# mk.py <build dir> <target> <source> <output> <old source dir or -> [defines]
b,t,src,out,over=sys.argv[1:6]; defs=sys.argv[6:]
root=os.path.dirname(os.path.dirname(os.path.abspath(b)))
n=open(b+'/build.ninja').read()
m=re.search(r'\nbuild [^\n]*/'+re.escape(t)+r'\.dir/[^\n]*\.cpp\.o: CXX_COMPILER[^\n]*\n((?:  [^\n]*\n)+)',n).group(1)
g=lambda k,s:re.search(r'  '+k+r' = ([^\n]*)',s).group(1)
flags,inc,de=g('FLAGS',m),g('INCLUDES',m),g('DEFINES',m)
if over!='-': inc=inc.replace(root+'/src/',over+'/src/')
flags=re.sub(r'-W\S+|-pedantic|-Werror\S*','',flags)
l=re.search(r'\nbuild bin/'+re.escape(t)+r': CXX_EXECUTABLE[^\n]*\n((?:  [^\n]*\n)+)',n).group(1)
lib=g('LINK_LIBRARIES',l)
try: lf=g('LINK_FLAGS',l)
except AttributeError: lf=''
cc=re.search(r'CMAKE_CXX_COMPILER:\w+=(.*)',open(b+'/CMakeCache.txt').read()).group(1)
cmd=f"cd {b} && {cc} {de} -UQT_NO_CAST_FROM_ASCII {inc} {flags} -isystem /usr/include/qt6/QtTest -w {' '.join(defs)} {src} -o {out} {lf} {lib} -lQt6Test"
sys.exit(subprocess.call(cmd,shell=True))
