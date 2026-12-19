#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

# The stock Sony camera app (proprietary-files.txt) replaces Aperture.
PRODUCT_NO_CAMERA := true

# Inherit from those products. Most specific first.
$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit_only.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/full_base_telephony.mk)

# Inherit from pdx267 device
$(call inherit-product, device/sony/pdx267/device.mk)

# Inherit some common Lineage stuff.
$(call inherit-product, vendor/lineage/config/common_full_phone.mk)

PRODUCT_NAME := lineage_pdx267
PRODUCT_DEVICE := pdx267
PRODUCT_MANUFACTURER := Sony
PRODUCT_BRAND := Sony
PRODUCT_MODEL := XQ-GE54

PRODUCT_GMS_CLIENTID_BASE := android-sonymobile

# As on stock, the partitions other than system carry Sony's platform names
# (device pdx267, model Pdx267, name pdx267): Dolby's audio effects turn most
# of their processing off unless ro.product.vendor_dlkm.{model,name} match.
# The names users and apps see are set in properties/product.prop, like in
# stock's product partition.
PRODUCT_BUILD_PROP_OVERRIDES += \
    BuildDesc="XQ-GE54_EEA-user 17 73.1.A.2.100 073001A002010001753941736 release-keys" \
    BuildFingerprint=Sony/XQ-GE54_EEA/XQ-GE:17/73.1.A.2.100/073001A002010001753941736:user/release-keys \
    DeviceProduct=pdx267 \
    ProductModel=Pdx267 \
    SystemDevice=XQ-GE \
    SystemName=XQ-GE54_EEA
