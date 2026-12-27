#!/usr/bin/env -S PYTHONPATH=../../../tools/extract-utils python3
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

import os
import re
import struct
from collections.abc import Iterator
from os import path
from typing import Any

from extract_utils.extract import ExtractCtx
from extract_utils.file import File
from extract_utils.fixups_blob import (
    BlobFixupCtx,
    blob_fixup,
    blob_fixups_user_type,
)
from extract_utils.fixups_lib import (
    lib_fixups,
    lib_fixups_user_type,
)
from extract_utils.main import (
    ExtractUtils,
    ExtractUtilsModule,
)
from extract_utils.makefiles import (
    MakefilesCtx,
    ProductPackagesCtx,
)
from extract_utils.tools import android_root
from extract_utils.utils import run_cmd

namespace_imports = [
    'device/sony/pdx267',
    'hardware/qcom-caf/sm8850',
    'hardware/qcom-caf/wlan',
    'hardware/sony',
    'vendor/qcom/opensource/audio-hal/st-hal-ar',
    'vendor/qcom/opensource/commonsys-intf/display',
    'vendor/qcom/opensource/commonsys/display',
    'vendor/qcom/opensource/dataservices',
]


def lib_fixup_vendor_suffix(lib: str, partition: str, *args, **kwargs):
    return f'{lib}_{partition}' if partition == 'vendor' else None


lib_fixups: lib_fixups_user_type = {
    **lib_fixups,
    (
        'com.qualcomm.qti.dpm.api@1.0',
        'vendor.qti.ImsRtpService-V2-ndk',
        'vendor.qti.diaghal-V1-ndk',
        'vendor.qti.diaghal@1.0',
        'vendor.qti.hardware.dpmaidlservice-V1-ndk',
        'vendor.qti.hardware.wifidisplaysession_aidl-V1-ndk',
        'vendor.qti.qccsyshal_aidl-V1-ndk',
    ): lib_fixup_vendor_suffix,
}

# DseeEffectImpl::effectProcessImpl()
dsee_process_name = (
    b'_ZN4aidl7android8hardware5audio6effect14DseeEffectImpl'
    b'17effectProcessImplEPfS5_i'
)


def limit_speaker_peaks(
    ctx: BlobFixupCtx,
    file: File,
    file_path: str,
    *args: Any,
    **kwargs: Any,
) -> None:
    """Keep the peaks of music below full scale in the DSP's speaker tuning.

    The compressor for music on the speakers ends with a limiter whose threshold
    is 2.5 dB above full scale for the left speaker and 0.5 dB for the right one.
    Nothing limits a single stream after it, so from about 7/8 of the volume on,
    loud music was clipped and crackled in the treble. All the other compressors
    in the file stay below full scale. Such a compressor gets the limiter that
    stock uses for low latency sound on the same speakers.
    """
    with open(file_path, 'rb') as f:
        data = bytearray(f.read())

    def read(pos: int, count: int) -> tuple[int, ...]:
        return struct.unpack_from(f'<{count}I', data, pos)

    # The file consists of chunks, each with a name and a size
    chunks = {}
    pos = 12
    while pos < len(data):
        name, size = struct.unpack_from('<4sI', data, pos)
        pos += 8
        chunks[name] = range(pos, pos + size)
        pos += size

    # CDLU has tables that select a tuning by the values of keys. A tuning is a
    # list of module and parameter IDs in CDDE and a list of data in CDDO, which
    # points to POOL.
    compressors = set()
    pos = chunks[b'CDLU'].start
    while pos < chunks[b'CDLU'].stop:
        num_keys, num_rows = read(pos, 2)
        pos += 8
        for _ in range(num_rows):
            ids, params = read(pos + num_keys * 4, 2)
            ids += chunks[b'CDDE'].start
            params += chunks[b'CDDO'].start
            pos += (num_keys + 3) * 4
            for i in range(read(ids, 1)[0]):
                # PARAM_ID_IIR_MBDRC_CONFIG_PARAMS
                if read(ids + 4 + i * 8, 2)[1] == 0x08001028:
                    offset = read(params + 4 + i * 4, 1)[0]
                    compressors.add(chunks[b'POOL'].start + offset + 4)

    # See iir_mbdrc_config_params_t and iir_mbdrc_per_ch_config_params_t in
    # https://github.com/AudioReach/audioreach-engine
    for compressor in compressors:
        num_bands, _, _, _, num_configs = read(compressor, 5)
        first_limiter = compressor + 20 + num_bands * 4 + 8
        limiters = [
            first_limiter + i * (num_bands * 108 - 4)
            for i in range(num_configs)
        ]
        if all(read(limiter, 1)[0] <= 1 << 27 for limiter in limiters):
            continue

        # 8 ms of delay and 88 ms of peak history, in seconds (Q15)
        struct.pack_into('<2I', data, compressor + 8, 262, 2884)
        for limiter in limiters:
            struct.pack_into(
                '<9I',
                data,
                limiter,
                119616686,  # Threshold: -1 dB (Q27)
                read(limiter + 4, 1)[0],  # The gain of the speaker stays
                32440,  # Gain recovery without a peak history (Q15)
                0,  # Waiting time in seconds (Q15)
                19595319,  # Attack (Q31)
                984038,  # Release (Q31)
                131072,  # Attack speed (Q15)
                131072,  # Release speed (Q15)
                126709705,  # Hard threshold: -0.5 dB (Q27)
            )

    with open(file_path, 'wb') as f:
        f.write(data)


blob_fixups: blob_fixups_user_type = {
    'system_ext/lib64/libwfdservice.so': blob_fixup()
        .replace_needed('android.media.audio.common.types-V4-cpp.so', 'android.media.audio.common.types-V5-cpp.so'),
    (
        'vendor/bin/hw/audiohalservice.qti',
        'vendor/bin/hw/vendor.qti.hardware.display.composer-service',
        'vendor/bin/poweropt-service',
        'vendor/lib64/camera/components/com.qti.node.fd.so',
        'vendor/lib64/hw/camera.qcom.core.so',
        'vendor/lib64/hw/libaudioeffecthal.qti.so',
        'vendor/lib64/libaodoptfeature.so',
        'vendor/lib64/libcamerapoweroptfeature.so',
        'vendor/lib64/libcamxdumpinforecorder.so',
        'vendor/lib64/libgamepoweroptfeature.so',
        'vendor/lib64/liblearningmodule.so',
        'vendor/lib64/liboffscreenpoweroptfeature.so',
        'vendor/lib64/libpowercallback.so',
        'vendor/lib64/libpowercore.so',
        'vendor/lib64/libpsmoptfeature.so',
        'vendor/lib64/libsdmclient.so',
        'vendor/lib64/libsdmcore.so',
        'vendor/lib64/libstandbyfeature.so',
        'vendor/lib64/libvideooptfeature.so',
        'vendor/lib64/soundfx/libquasar.so',
        'vendor/lib64/soundfx/libtsrmspataidl.so',
    ): blob_fixup()
        .replace_needed('libtinyxml2.so', 'libtinyxml2-v36.so'),
    # The color tables for videos that the GPU composes are made for Qualcomm's
    # changes to stock's SurfaceFlinger. composer-shim translates them.
    'vendor/bin/hw/vendor.qti.hardware.display.composer-service': blob_fixup()
        .add_needed('libcomposer_luts_shim.so'),
    # The adapters in bluetooth put aptX Adaptive between LineageOS' Bluetooth
    # stack and these HALs. Both HALs register their service through them.
    'vendor/bin/hw/android.hardware.bluetooth@aidl-service-qti': blob_fixup()
        .add_needed('libbluetooth_hci_adapter.so'),
    'vendor/lib64/hw/android.hardware.bluetooth.audio-impl-qti.so': blob_fixup()
        .add_needed('libbluetooth_audio_adapter.so')
        .clear_symbol_version('AServiceManager_addService')
        .binary_regex_replace(b'AServiceManager_addService', b'AudioAdapter_addHalService'),
    # When the settings of the Bluetooth connection change, PAL mutes the streams
    # and waits 0.2 seconds for the rest of the sound before it restarts them. The
    # connection is closed at that point, so this only makes the gap longer. The
    # patch always jumps over the wait in ResourceManager::a2dpReconfig().
    'vendor/lib64/libar-pal.so': blob_fixup()
        .sig_replace('97 01 00 34 08 7D 80 52 E8 7E A8 9B', '0C 00 00 14'),
    'vendor/etc/acdbdata/canoe_qrd/QRD_acdb_cal.acdb': blob_fixup()
        .call(limit_speaker_peaks, need_tmp_dir=False),
    # The stock effects and HAL keep stock's builds of these AOSP libraries,
    # which follow the Android 16 audio AIDL types and classes.
    (
        'vendor/lib64/libaudioserviceexampleimpl.so',
        'vendor/lib64/soundfx/libbundleaidl.so',
        'vendor/lib64/soundfx/libdlbvolaidl.so',
        'vendor/lib64/soundfx/libdownmixaidl.so',
        'vendor/lib64/soundfx/libdseeaidl.so',
        'vendor/lib64/soundfx/libdynamicsprocessingaidl.so',
        'vendor/lib64/soundfx/libloudnessenhanceraidl.so',
        'vendor/lib64/soundfx/libreverbaidl.so',
        'vendor/lib64/soundfx/libswdapaidl.so',
        'vendor/lib64/soundfx/libswgamedapaidl.so',
        'vendor/lib64/soundfx/libswspatializeraidl.so',
        'vendor/lib64/soundfx/libtsrmspataidl.so',
        'vendor/lib64/soundfx/libtsrspataidl.so',
        'vendor/lib64/soundfx/libtsrupmixaidl.so',
        'vendor/lib64/soundfx/libvisualizeraidl.so',
    ): blob_fixup()
        .replace_needed('libaudio_aidl_conversion_common_ndk.so', 'libaudio_aidl_conversion_common_ndk-v36.so'),
    (
        'vendor/lib64/hw/android.hardware.bluetooth.audio_sw.so',
        'vendor/lib64/hw/libaudiocorehal.default.so',
        'vendor/lib64/libaudioserviceexampleimpl.so',
        'vendor/lib64/soundfx/libbundleaidl.so',
        'vendor/lib64/soundfx/libdlbvolaidl.so',
        'vendor/lib64/soundfx/libdownmixaidl.so',
        'vendor/lib64/soundfx/libdseeaidl.so',
        'vendor/lib64/soundfx/libdynamicsprocessingaidl.so',
        'vendor/lib64/soundfx/libloudnessenhanceraidl.so',
        'vendor/lib64/soundfx/libreverbaidl.so',
        'vendor/lib64/soundfx/libswdapaidl.so',
        'vendor/lib64/soundfx/libswgamedapaidl.so',
        'vendor/lib64/soundfx/libswspatializeraidl.so',
        'vendor/lib64/soundfx/libtsrmspataidl.so',
        'vendor/lib64/soundfx/libtsrspataidl.so',
        'vendor/lib64/soundfx/libtsrupmixaidl.so',
        'vendor/lib64/soundfx/libvisualizeraidl.so',
    ): blob_fixup()
        .replace_needed('libaudioaidlcommon.so', 'libaudioaidlcommon-v36.so'),
    # While a stream has an effect of its own, AudioFlinger pauses the effects
    # on the output mix. Here every media stream has one, Dolby's volume
    # listener. Stock's AudioFlinger exempts Dolby, DSEE and 360 Upmix by their
    # IDs. LineageOS' exempts the Dolby effect type 46d279d9, which the blob
    # does not report (it has AOSP's example type), so all three get that type.
    'vendor/lib64/soundfx/libswdapaidl.so': blob_fixup()
        .binary_regex_replace(b'fa81dbde-588b-11ed-9b6a-0242ac120002', b'46d279d9-9be7-453d-9d7c-ef937f675587'),
    # The type is the second of the two IDs. UpmixAudioEffect opened the effect
    # by it, and now uses the UUID.
    'vendor/lib64/soundfx/libtsrupmixaidl.so': blob_fixup()
        .binary_regex_replace(
            b'(eced456e-a166-fcf1-5c7b-44a2701daa1c\x00)eced456e-a166-fcf1-5c7b-44a2701daa1c',
            b'\\g<1>46d279d9-9be7-453d-9d7c-ef937f675587',
        ),
    'system_ext/framework/com.sony.threesixtyra.audiofx.jar': blob_fixup()
        .apktool_patch('blob-patches/com.sony.threesixtyra.audiofx.patch'),
    # DSEE has one ID for both its type and its UUID, so its users need the new
    # one too. SoundEnhancement takes it from the library, not from its own copy.
    #
    # The effect passes the music on unchanged, because stock's AudioFlinger does
    # the processing. Without a function of this name, the linker takes the one in
    # dsee/effect.cpp.
    'vendor/lib64/soundfx/libdseeaidl.so': blob_fixup()
        .add_needed('libdsee_ultimate.so')
        .binary_regex_replace(dsee_process_name, b'dsee_ultimate_process'.ljust(len(dsee_process_name), b'\0'))
        .binary_regex_replace(b'0ca9dd34-7a41-11ee-b962-0242ac120002', b'46d279d9-9be7-453d-9d7c-ef937f675587'),
    'vendor/etc/audio/sku_canoe/audio_effects_config.xml': blob_fixup()
        .regex_replace('0ca9dd34-7a41-11ee-b962-0242ac120002', '46d279d9-9be7-453d-9d7c-ef937f675587'),
    'system_ext/framework/com.sony.soundenhancement.libs.jar': blob_fixup()
        .apktool_patch('blob-patches/com.sony.soundenhancement.libs.patch'),
    'system_ext/priv-app/DseeService/DseeService.apk': blob_fixup()
        .apktool_patch('blob-patches/DseeService.patch'),
    # The Dolby and MPEG-H decoders derive from Android 16's SimpleC2Component,
    # so they keep stock's copies of the Codec2 software base libraries.
    (
        'vendor/lib64/libcodec2_soft_ac4dec.so',
        'vendor/lib64/libcodec2_soft_ddpdec.so',
    ): blob_fixup()
        .replace_needed('libcodec2_soft_common.so', 'libcodec2_soft_common-v36.so'),
    (
        'vendor/lib64/libcodec2_soft_common-v36.so',
        'vendor/lib64/libcodec2_soft_mha1dec.so',
        'vendor/lib64/libcodec2_soft_mhm1dec.so',
    ): blob_fixup()
        .replace_needed('libcodec2_soft_common.so', 'libcodec2_soft_common-v36.so')
        .replace_needed('libsfplugin_ccodec_utils.so', 'libsfplugin_ccodec_utils-v36.so'),
    (
        'vendor/bin/hw/android.hardware.security.keymint-service-spu-qti',
        'vendor/lib64/libspukeymint.so',
    ): blob_fixup()
        .replace_needed('android.hardware.security.sharedsecret-V2-ndk.so', 'android.hardware.security.sharedsecret-V1-ndk.so'),
    (
        'vendor/bin/hw/vendor.qti.media.c2@1.0-service',
        'vendor/bin/hw/vendor.qti.media.c2audio@1.0-service',
    ): blob_fixup()
        .replace_needed('android.hardware.media.c2-V1-ndk.so', 'android.hardware.media.c2-V2-ndk.so'),
    (
        'vendor/bin/keyprovd',
        'vendor/lib64/libspukeymintprovision.so',
    ): blob_fixup()
        .remove_needed('android.hardware.security.keymint-V2-ndk.so'),
    # CneApp gave the modem the last address of the Wi-Fi, even an outdated one,
    # so that Wi-Fi calling could not look up the carrier's gateway.
    'vendor/app/CneApp/CneApp.apk': blob_fixup()
        .apktool_patch('blob-patches/CneApp.patch'),
    'vendor/etc/gps.conf': blob_fixup()
        .binary_regex_replace(b'com.sonymobile.gps.locationattribution', b'com.google.android.carrierlocation')
        .binary_regex_replace(b'DEBUG_LEVEL = 3', b'DEBUG_LEVEL = 2'),
    'vendor/etc/init/init_thermal-engine-v2.rc': blob_fixup()
        .regex_replace(r'(service thermal-engine .*\n)', r'\1\tdisabled\n'),
    # It downloads data for GPS from Qualcomm. LineageOS sets this property from
    # "Use assisted GPS" in the location settings, which is off by default.
    'vendor/etc/init/xtra-daemon.rc': blob_fixup()
        .regex_replace(
            r'(service xtra-daemon .*\n(?:[ \t]+.*\n)*)',
            r'\1    disabled\n'
            r'\n'
            r'on property:persist.sys.xtra-daemon.enabled=true\n'
            r'    start xtra-daemon\n'
            r'\n'
            r'on property:persist.sys.xtra-daemon.enabled=false\n'
            r'    stop xtra-daemon\n',
        ),
    (
        'vendor/etc/media_codecs_canoe_sku1.xml',
        'vendor/etc/media_codecs_canoe_sku2.xml',
        'vendor/etc/media_codecs_canoe_sku3.xml',
        'vendor/etc/media_codecs_canoe_v1.xml',
        'vendor/etc/media_codecs_canoe_v2.xml',
        'vendor/etc/media_codecs_canoe_v3.xml',
    ): blob_fixup()
        .regex_replace('.*media_codecs_(google_audio|google_c2|google_telephony|google_video).*\n', ''),
    'vendor/etc/seccomp_policy/syshealthmon.policy': blob_fixup()
        .add_line_if_missing('clock_gettime: 1'),
    (
        'vendor/etc/vintf/manifest/c2_manifest_vendor.xml',
        'vendor/etc/vintf/manifest/c2_manifest_vendor_audio.xml',
    ): blob_fixup()
        .regex_replace(r'(\s*)(<name>android.hardware.media.c2</name>)(?:\s*<version>\d+</version>)?', r'\1\2\1<version>2</version>'),
    'vendor/etc/vintf/manifest/qms-saidl.xml': blob_fixup()
        .regex_replace(r'\s*<hal format="aidl">\s*<name>vendor\.qti\.data\.dmapconsent</name>\s*<version>2</version>\s*<fqname>IService/default</fqname>\s*</hal>', ''),
    'vendor/etc/wifi/peach_v2/WCNSS_qcom_cfg.ini': blob_fixup()
        .regex_replace('gindoor_channel_support=0', 'gindoor_channel_support=1'),
    # Sony's night mode for other camera apps returned a single unprocessed frame.
    'vendor/framework/com.sonymobile.camera.extensions_impl.jar': blob_fixup()
        .apktool_patch('blob-patches/CameraExtensions.patch'),
    'vendor/lib64/camera/components/com.qti.node.dewarp.so': blob_fixup()
        .replace_needed('android.hardware.graphics.allocator-V1-ndk.so', 'android.hardware.graphics.allocator-V2-ndk.so'),
    'vendor/lib64/libaudioserviceexampleimpl.so': blob_fixup()
        .add_needed('libaudioutils_shim.so')
        .add_needed('libbluetooth_audio_session_aidl_shim.so'),
    'vendor/lib64/libqcodec2_core.so': blob_fixup()
        .replace_needed('android.hardware.graphics.common-V5-ndk.so', 'android.hardware.graphics.common-V7-ndk.so'),
    'vendor/lib64/vendor.qti.hardware.camera.offlinecamera-V2-ndk_vendor.so': blob_fixup()
        .replace_needed('android.hardware.camera.device-V2-ndk.so', 'android.hardware.camera.device-V3-ndk.so'),
    'vendor/lib64/vendor.qti.hardware.camera.offlinecamera-service-impl.so': blob_fixup()
        .replace_needed('android.hardware.graphics.allocator-V1-ndk.so', 'android.hardware.graphics.allocator-V2-ndk.so')
        .replace_needed('vendor.qti.hardware.camera.offlinecamera-V2-ndk.so', 'vendor.qti.hardware.camera.offlinecamera-V2-ndk_vendor.so'),
    'vendor/lib64/vendor.somc.hardware.aidlradio-V1-ndk.so': blob_fixup()
        .replace_needed('android.hardware.radio-V1-ndk.so', 'android.hardware.radio-V4-ndk.so'),
}  # fmt: skip

# Each image has a patch level of its own, so take each from its own source
stock_patch_levels = {
    'BOOT_SECURITY_PATCH': (
        'boot/avb.prop',
        'com.android.build.boot.security_patch',
    ),
    'VENDOR_SECURITY_PATCH': (
        'vendor/build.prop',
        'ro.vendor.build.security_patch',
    ),
}

# Properties with the version of a blob, for the partition that has them on stock
stock_version_props = {
    'PRODUCT_PRODUCT_PROPERTIES': (
        'product/etc/build.prop',
        [
            'ro.vendor.audio.setting_ui_version',
        ],
    ),
    'PRODUCT_VENDOR_PROPERTIES': (
        'vendor/build.prop',
        [
            'ro.vendor.dolby.dax.version',
            'ro.vendor.perf-hal.ver',
        ],
    ),
}

avbtool_path = path.join(android_root, 'external/avb/avbtool.py')


def write_boot_avb_props(
    ctx: ExtractCtx,
    file_path: str,
    work_dir: str,
    *args: Any,
    **kwargs: Any,
) -> None:
    """Write the AVB properties of the stock boot image to boot/avb.prop."""
    info = run_cmd([avbtool_path, 'info_image', '--image', file_path])
    props = re.findall(r"Prop: (\S+) -> '(.*)'", info)

    boot_dir = path.join(work_dir, 'boot')
    os.makedirs(boot_dir, exist_ok=True)
    with open(path.join(boot_dir, 'avb.prop'), 'w', encoding='utf-8') as f:
        f.writelines(f'{name}={value}\n' for name, value in props)


def read_protobuf(data: bytes) -> Iterator[tuple[int, Any]]:
    """Yield the number and the value of each field of a protobuf message."""
    pos = 0

    def read_varint() -> int:
        nonlocal pos
        value = shift = 0
        while True:
            byte = data[pos]
            pos += 1
            value |= (byte & 0x7F) << shift
            shift += 7
            if byte < 0x80:
                return value

    while pos < len(data):
        key = read_varint()
        value: Any = read_varint()
        if key & 7 == 2:
            # The number was the length of a string or a message
            pos += value
            value = data[pos - value : pos]
        elif key & 7 != 0:
            raise ValueError(f'Unexpected protobuf wire type {key & 7}')

        yield key >> 3, value


def read_payload_partitions(file_path: str) -> set[str]:
    """Return the partitions that an OTA payload writes."""
    with open(file_path, 'rb') as f:
        magic, _, manifest_size, _ = struct.unpack('>4sQQI', f.read(24))
        if magic != b'CrAU':
            raise ValueError(f'{file_path} is not an OTA payload')

        manifest = f.read(manifest_size)

    # See DeltaArchiveManifest.partitions and PartitionUpdate.partition_name in
    # system/update_engine/update_metadata.proto
    return {
        name.decode()
        for field, partition in read_protobuf(manifest)
        if field == 13
        for partition_field, name in read_protobuf(partition)
        if partition_field == 1
    }


def check_ota_partitions(
    ctx: ExtractCtx,
    file_path: str,
    work_dir: str,
    *args: Any,
    **kwargs: Any,
) -> None:
    """Stop if the stock OTA writes a partition that ours would leave out.

    The slot would then boot with a mix of old and new firmware.
    """
    board_config_path = path.join(module.device_path, 'BoardConfig.mk')
    with open(board_config_path, encoding='utf-8') as f:
        built = re.search(
            r'^AB_OTA_PARTITIONS \+= \\\n((?:.*\\\n)*.*)$',
            f.read(),
            re.MULTILINE,
        )

    assert built is not None
    ours = set(built[1].replace('\\', '').split())
    ours.update(file.root for file in module.get_firmware_files())

    missing = read_payload_partitions(file_path) - ours
    if missing:
        raise ValueError(
            f'The stock OTA also writes {", ".join(sorted(missing))}. '
            'See "Firmware" in README.md before adding it to '
            'proprietary-firmware.txt.'
        )


def read_stock_prop(ctx: ProductPackagesCtx, file: str, name: str) -> str:
    file_path = path.join(ctx.vendor_prop_path, file)
    if not path.isfile(file_path):
        raise ValueError(
            f'{file_path} is missing: extract from the stock OTA first'
        )

    props = {}
    with open(file_path, encoding='utf-8') as f:
        for line in f:
            key, _, value = line.strip().partition('=')
            # Stock sets some properties twice. Like in init, the last one wins.
            props[key] = value

    if not props.get(name):
        raise ValueError(f'{name} is not set in the stock {file}')

    return props[name]


def write_firmware_values(ctx: MakefilesCtx, packages_ctx: ProductPackagesCtx):
    """Let the build use the values of the extracted firmware."""
    ctx.board_config_mk_out.write('\n')
    for variable, (file, name) in stock_patch_levels.items():
        value = read_stock_prop(packages_ctx, file, name)
        if not re.fullmatch(r'\d{4}-\d{2}-\d{2}', value):
            raise ValueError(f'Unexpected {name} in the stock {file}: {value}')

        ctx.board_config_mk_out.write(f'{variable} := {value}\n')

    for variable, (file, names) in stock_version_props.items():
        ctx.product_mk_out.write(f'\n{variable} +=')
        for name in names:
            value = read_stock_prop(packages_ctx, file, name)
            ctx.product_mk_out.write(f' \\\n    {name}={value}')
        ctx.product_mk_out.write('\n')


module = ExtractUtilsModule(
    'pdx267',
    'sony',
    blob_fixups=blob_fixups,
    lib_fixups=lib_fixups,
    namespace_imports=namespace_imports,
    extract_fns={
        r'boot\.img$': write_boot_avb_props,
        r'payload\.bin$': check_ota_partitions,
    },
    add_firmware_proprietary_file=True,
    skip_main_proprietary_file=True,
)
module.add_proprietary_file(
    'proprietary-files.txt',
    post_makefile_generation_fn=write_firmware_values,
)

if __name__ == '__main__':
    utils = ExtractUtils.device(module)
    utils.run()
