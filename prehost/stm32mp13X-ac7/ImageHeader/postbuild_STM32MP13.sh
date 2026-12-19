#!/bin/bash -
# ******************************************************************************
# @file      postbuild_STM32MP13.sh
# @author    MCD Application Team
# @brief     postbuild command script
#*****************************************************************************
# @attention
#
# Copyright (c) 2022 STMicroelectronics.
# All rights reserved.
#
# This software is licensed under terms that can be found in the LICENSE file
# in the root directory of this software component.
# If no LICENSE file comes with this software, it is provided AS-IS.
#
#*****************************************************************************

# arg1 : toolchain bin directory path
# arg2 : elf file base name (without .elf extension)
CompilerPath="${1}"
elf_file_basename="${2}"

debug=1

local_script_path=$(dirname $0)
local_script_path=$(readlink -f ${local_script_path})

case "$(uname -s)" in
  Linux)
    #line for python
    echo Postbuild with python script
    imgtool="${local_script_path}/Python3/Stm32ImageAddHeader.py"
    cmd="python3"
    ;;
  *)
    #line for window executable
    echo Postbuild with windows executable
    imgtool="${local_script_path}/exe.win-amd64-2.7/Stm32ImageAddHeader.exe"
    cmd=""
    ;;
esac

readelf_path=$(find "${CompilerPath}" -name "*readelf*" -print -quit)
objcopy_path=$(find "${CompilerPath}" -name "*objcopy*" -print -quit)
objdump_path=$(find "${CompilerPath}" -name "*objdump*" -print -quit)

if [ ! -x "${readelf_path}" ] || [ ! -x "${objcopy_path}" ] || [ ! -x "${objdump_path}" ]; then
  echo "ARM GCC binutils not found in ${CompilerPath}"
  exit 1
fi

if [ ${debug} -ne 0 ] ; then
  echo "<D> readelf_path                =<${readelf_path}>"
  echo "<D> objcopy_path                =<${objcopy_path}>"
fi

elf_entry_point=$("${readelf_path}" -h "${elf_file_basename}.elf" | awk '/Entry point address:/ {print $4; exit}')
if [ ${debug} -ne 0 ] ; then
  echo "<D> elf_entry_point             =<$elf_entry_point>"
fi

elf_load_address=$("${objdump_path}" -h "${elf_file_basename}.elf" | awk '$2 == ".RESET" {print $4; exit}')
if [ -z "${elf_entry_point}" ] || [ -z "${elf_load_address}" ]; then
  echo "Cannot determine ELF entry point or .RESET load address"
  exit 1
fi
if [ ${debug} -ne 0 ] ; then
  echo "<D> elf_load_address            =<0x${elf_load_address}>"
fi

# elf_entry_point is in format 0x%x so Reformat to 0x%08X and process entry-point address
formatted_ep_addr=$(printf "%08x" $((elf_entry_point)))
formatted_load_addr=$(printf "%08x" $((0x${elf_load_address})))
if [ ${debug} -ne 0 ] ; then
  echo "<D> formatted_ep_addr           =<$formatted_ep_addr>"
  echo "<D> formatted_load_addr         =<$formatted_load_addr>"
fi

"${objcopy_path}" -O binary "${elf_file_basename}.elf" "${elf_file_basename}_postbuild.bin"
if [ $? -ne 0 ]; then
  echo "objcopy failed"
  exit 1
fi


if [ -n "${cmd}" ]; then
  "${cmd}" "${imgtool}" "${elf_file_basename}_postbuild.bin" "${elf_file_basename}.stm32" \
    -hv 2.0 -bt 10 -ep "${formatted_ep_addr}" -la "${formatted_load_addr}"
else
  "${imgtool}" "${elf_file_basename}_postbuild.bin" "${elf_file_basename}.stm32" \
    -hv 2.0 -bt 10 -ep "${formatted_ep_addr}" -la "${formatted_load_addr}"
fi
ret=$?

if [ ${debug} -eq 0 ] ; then
  rm -f ${elf_file_basename}_postbuild.bin
fi


crt_path=`pwd`


if [ ${ret} -eq 0 ] ; then
  echo current in ${crt_path}
  echo "${elf_file_basename}.elf stm32 image header added. Output file: ${elf_file_basename}.stm32"
  cp "${elf_file_basename}.stm32" "${crt_path}/../Result/${elf_file_basename}.stm32" || exit 1
  cp "${elf_file_basename}.stm32" "${ubinpath}/ARM/STM32MP13/" || exit 1
else
  echo "postbuild_STM32MP13.sh failed"
fi
