/*
 * [Input] Prepared appearance assets, remote stats/slots, and asset OTA errors.
 * [Output] Integrity digests, sync plans, slot fallback, ACK policy, and stable pack IDs.
 * [Pos] Pure appearance transaction contract beneath usb_serial.rs.
 * [Sync] If this file changes, update `pc/.folder.md`.
 */

use serde_json::Value;
use sha2::{Digest, Sha256};
use std::collections::HashMap;
use std::io::Read;
use std::path::PathBuf;

const FNV1A64_OFFSET: u64 = 0xcbf29ce484222325;
const FNV1A64_PRIME: u64 = 0x00000100000001b3;
pub(super) const P4_BUILTIN_APPEARANCE_SLOT: u32 = 0;
pub(super) const P4_RAW_APPEARANCE_SLOT: u32 = 1;

#[derive(Debug, Clone)]
pub(super) struct AppearanceAssetEntry {
    pub(super) family_name: String,
    pub(super) kind: &'static str,
    pub(super) source_path: PathBuf,
    pub(super) device_path: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) struct AppearanceAssetDigest {
    pub(super) kind: &'static str,
    pub(super) device_path: String,
    pub(super) size: u64,
    pub(super) checksum: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) struct AssetRemoteStat {
    pub(super) size: u64,
    pub(super) checksum: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) struct P4AppearanceSlot {
    pub(super) slot: u32,
    pub(super) pack_id: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) struct P4AppearanceSlotState {
    pub(super) active_slot: Option<u32>,
    pub(super) slots: Vec<P4AppearanceSlot>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum P4CachedPackActivation {
    NotFound,
    AlreadyActive,
    Activated,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) enum P4AppearanceSource {
    Builtin,
    Flash(u32),
    Tf,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) struct P4AppearanceInventory {
    pub(super) active_source: Option<P4AppearanceSource>,
    pub(super) active_pack_id: Option<String>,
    pub(super) slots: Vec<P4AppearanceSlot>,
    pub(super) tf_packs: Vec<String>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum P4CachedPackResolution {
    FlashHit(u32),
    TfHit,
    NotFound,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) enum AppearanceSyncPlan {
    Full,
    AudioPatch(Vec<String>),
    Skip,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum AppearanceFullSyncMode {
    Verified,
    LegacyCommitOnly,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum AppearanceAssetAckPhase {
    Begin,
    Stat,
    File,
    Patch,
    Commit,
}

pub(super) fn asset_checksum_hex(bytes: &[u8]) -> String {
    let checksum = fnv1a64_update(FNV1A64_OFFSET, bytes);
    format!("{checksum:016x}")
}

fn fnv1a64_update(mut checksum: u64, bytes: &[u8]) -> u64 {
    for byte in bytes {
        checksum ^= u64::from(*byte);
        checksum = checksum.wrapping_mul(FNV1A64_PRIME);
    }
    checksum
}

pub(super) fn digest_appearance_assets(
    assets: &[AppearanceAssetEntry],
) -> Result<Vec<AppearanceAssetDigest>, String> {
    assets.iter().map(digest_appearance_asset).collect()
}

fn digest_appearance_asset(asset: &AppearanceAssetEntry) -> Result<AppearanceAssetDigest, String> {
    let bytes = std::fs::read(&asset.source_path).map_err(|error| {
        let label = if asset.kind == "audio" {
            "读取音效失败"
        } else {
            "读取视频失败"
        };
        format!("{} {}: {}", label, asset.family_name, error)
    })?;
    Ok(AppearanceAssetDigest {
        kind: asset.kind,
        device_path: asset.device_path.clone(),
        size: bytes.len() as u64,
        checksum: asset_checksum_hex(&bytes),
    })
}

pub(super) fn plan_appearance_sync_from_digests(
    local: &[AppearanceAssetDigest],
    remote: &HashMap<String, AssetRemoteStat>,
    remote_has_removed_audio: bool,
) -> AppearanceSyncPlan {
    for asset in local.iter().filter(|asset| asset.kind != "audio") {
        let Some(stat) = remote.get(&asset.device_path) else {
            return AppearanceSyncPlan::Full;
        };
        if stat.size != asset.size || stat.checksum != asset.checksum {
            return AppearanceSyncPlan::Full;
        }
    }

    if remote_has_removed_audio {
        return AppearanceSyncPlan::Full;
    }

    let changed_audio = local
        .iter()
        .filter(|asset| asset.kind == "audio")
        .filter_map(|asset| {
            let stat = remote.get(&asset.device_path)?;
            if stat.size == asset.size && stat.checksum == asset.checksum {
                None
            } else {
                Some(asset.device_path.clone())
            }
        })
        .chain(
            local
                .iter()
                .filter(|asset| asset.kind == "audio" && !remote.contains_key(&asset.device_path))
                .map(|asset| asset.device_path.clone()),
        )
        .collect::<Vec<_>>();

    if changed_audio.is_empty() {
        AppearanceSyncPlan::Skip
    } else {
        AppearanceSyncPlan::AudioPatch(changed_audio)
    }
}

pub(super) fn build_asset_file_commit_payload(
    transfer_id: &str,
    path: &str,
    size: u64,
    checksum: &str,
    chunk_count: u64,
) -> Value {
    serde_json::json!({
        "transferId": transfer_id,
        "path": path,
        "size": size,
        "checksum": checksum,
        "chunkCount": chunk_count,
    })
}

pub(super) fn parse_p4_appearance_slot_state(
    payload: &Value,
) -> Result<P4AppearanceSlotState, String> {
    let active_slot = payload
        .get("activeSlot")
        .and_then(Value::as_u64)
        .and_then(|value| u32::try_from(value).ok());
    let slots = payload
        .get("slots")
        .and_then(Value::as_array)
        .ok_or_else(|| "P4 slot query response does not contain slots".to_string())?
        .iter()
        .filter(|slot| slot.get("valid").and_then(Value::as_bool).unwrap_or(true))
        .filter_map(|slot| {
            let slot_index = slot
                .get("slot")
                .and_then(Value::as_u64)
                .and_then(|value| u32::try_from(value).ok())?;
            let pack_id = slot
                .get("packId")
                .and_then(Value::as_str)
                .filter(|value| !value.is_empty())?;
            Some(P4AppearanceSlot {
                slot: slot_index,
                pack_id: pack_id.to_string(),
            })
        })
        .collect();
    Ok(P4AppearanceSlotState { active_slot, slots })
}

fn valid_p4_pack_id(value: &str) -> bool {
    value.len() == 64
        && value
            .bytes()
            .all(|byte| byte.is_ascii_digit() || (b'a'..=b'f').contains(&byte))
}

pub(super) fn parse_p4_appearance_inventory(
    payload: &Value,
) -> Result<P4AppearanceInventory, String> {
    let slots = payload
        .get("slots")
        .and_then(Value::as_array)
        .ok_or_else(|| "P4 appearance inventory does not contain slots".to_string())?
        .iter()
        .filter(|slot| slot.get("valid").and_then(Value::as_bool) == Some(true))
        .filter_map(|slot| {
            let slot_index = slot
                .get("slot")
                .and_then(Value::as_u64)
                .and_then(|value| u32::try_from(value).ok())?;
            let pack_id = slot
                .get("packId")
                .and_then(Value::as_str)
                .filter(|value| valid_p4_pack_id(value))?;
            Some(P4AppearanceSlot {
                slot: slot_index,
                pack_id: pack_id.to_string(),
            })
        })
        .collect::<Vec<_>>();
    let tf_packs: Vec<String> = payload
        .get("tfPacks")
        .and_then(Value::as_array)
        .map(|packs| {
            packs
                .iter()
                .filter(|pack| pack.get("complete").and_then(Value::as_bool) == Some(true))
                .filter_map(|pack| pack.get("packId").and_then(Value::as_str))
                .filter(|pack_id| valid_p4_pack_id(pack_id))
                .map(str::to_string)
                .collect()
        })
        .unwrap_or_default();
    let active_pack_id = payload
        .get("activePackId")
        .and_then(Value::as_str)
        .filter(|value| valid_p4_pack_id(value))
        .map(str::to_string);
    let active_source = match payload.get("activeSource").and_then(Value::as_str) {
        Some("builtin") => Some(P4AppearanceSource::Builtin),
        Some("tf") => active_pack_id
            .as_ref()
            .filter(|pack_id| tf_packs.iter().any(|stored| stored == *pack_id))
            .map(|_| P4AppearanceSource::Tf),
        Some("flash") => payload
            .get("activeSlot")
            .and_then(Value::as_u64)
            .and_then(|value| u32::try_from(value).ok())
            .filter(|slot| {
                active_pack_id.as_ref().is_some_and(|pack_id| {
                    slots.iter().any(|entry| entry.slot == *slot && entry.pack_id == *pack_id)
                })
            })
            .map(P4AppearanceSource::Flash),
        _ => None,
    };
    Ok(P4AppearanceInventory {
        active_source,
        active_pack_id,
        slots,
        tf_packs,
    })
}

pub(super) fn resolve_p4_cached_pack(
    inventory: &P4AppearanceInventory,
    pack_id: &str,
) -> P4CachedPackResolution {
    if !valid_p4_pack_id(pack_id) {
        return P4CachedPackResolution::NotFound;
    }
    if let Some(slot) = inventory
        .slots
        .iter()
        .find(|slot| slot.pack_id == pack_id)
        .map(|slot| slot.slot)
    {
        return P4CachedPackResolution::FlashHit(slot);
    }
    if inventory.tf_packs.iter().any(|stored| stored == pack_id) {
        return P4CachedPackResolution::TfHit;
    }
    P4CachedPackResolution::NotFound
}

/// `appearance/tf-list` is a physical-card inventory.  Accept a card entry
/// only when both its raw image and the manifest required for activation are
/// present; a bare `.RAW` file is deliberately a cache miss.
pub(super) fn tf_listing_has_complete_p4_pack(listing: &Value, pack_id: &str) -> bool {
    valid_p4_pack_id(pack_id)
        && listing
            .get("items")
            .and_then(Value::as_array)
            .is_some_and(|items| {
                items.iter().any(|entry| {
                    entry.get("packId").and_then(Value::as_str) == Some(pack_id)
                        && entry.get("hasManifest").and_then(Value::as_bool) == Some(true)
                        && entry.get("bytes").and_then(Value::as_u64).is_some_and(|bytes| bytes > 4096)
                })
            })
}

pub(super) fn p4_raw_transfer_fallback_slot(
    state: &P4AppearanceSlotState,
) -> Option<&P4AppearanceSlot> {
    if state.active_slot != Some(P4_RAW_APPEARANCE_SLOT) {
        return None;
    }
    state
        .slots
        .iter()
        .find(|slot| slot.slot == P4_BUILTIN_APPEARANCE_SLOT)
}

// A protected factory appearance is addressed by its slot identity, not the
// desktop bundle hash (which may differ after audio-only product updates).
pub(super) fn p4_builtin_slot(state: &P4AppearanceSlotState) -> Result<&P4AppearanceSlot, String> {
    state.slots.iter().find(|slot| slot.slot == P4_BUILTIN_APPEARANCE_SLOT)
        .ok_or_else(|| "设备内置形象不可用；请修复出厂素材。未覆盖自定义形象，也未自动重传。".to_string())
}

pub(super) fn parse_missing_asset_ack_phase(error: &str) -> Option<AppearanceAssetAckPhase> {
    if !error.contains("未收到板端素材 OTA 确认:") {
        return None;
    }
    if error.contains("phase=begin") {
        return Some(AppearanceAssetAckPhase::Begin);
    }
    if error.contains("phase=stat") {
        return Some(AppearanceAssetAckPhase::Stat);
    }
    if error.contains("phase=file") {
        return Some(AppearanceAssetAckPhase::File);
    }
    if error.contains("phase=patch") {
        return Some(AppearanceAssetAckPhase::Patch);
    }
    if error.contains("phase=commit") {
        return Some(AppearanceAssetAckPhase::Commit);
    }
    None
}

pub(super) fn should_retry_appearance_with_legacy_full_sync(error: &str) -> bool {
    matches!(
        parse_missing_asset_ack_phase(error),
        Some(
            AppearanceAssetAckPhase::Stat
                | AppearanceAssetAckPhase::File
                | AppearanceAssetAckPhase::Patch
        )
    )
}

pub(super) fn compute_p4_pack_id(
    assets: &[AppearanceAssetEntry],
    manifest_identity: &[u8],
) -> Result<String, String> {
    let mut ordered = assets.iter().collect::<Vec<_>>();
    ordered.sort_by(|left, right| left.device_path.cmp(&right.device_path));
    let mut digest = Sha256::new();
    digest.update(b"pet-manager-p4-pack-v1\0");
    digest.update((manifest_identity.len() as u64).to_le_bytes());
    digest.update(manifest_identity);
    for asset in ordered {
        let path = asset.device_path.as_bytes();
        digest.update((path.len() as u64).to_le_bytes());
        digest.update(path);
        let mut file = std::fs::File::open(&asset.source_path).map_err(|error| {
            format!(
                "open P4 pack asset failed {}: {}",
                asset.source_path.display(),
                error
            )
        })?;
        let size = file
            .metadata()
            .map_err(|error| {
                format!(
                    "stat P4 pack asset failed {}: {}",
                    asset.source_path.display(),
                    error
                )
            })?
            .len();
        digest.update(size.to_le_bytes());
        let mut buffer = [0u8; 64 * 1024];
        loop {
            let read = file.read(&mut buffer).map_err(|error| {
                format!(
                    "read P4 pack asset failed {}: {}",
                    asset.source_path.display(),
                    error
                )
            })?;
            if read == 0 {
                break;
            }
            digest.update(&buffer[..read]);
        }
    }
    Ok(format!("{:x}", digest.finalize()))
}

pub(super) fn p4_pack_id_from_assets(assets: &[AppearanceAssetEntry]) -> Result<String, String> {
    let manifest = assets
        .iter()
        .find(|asset| asset.device_path == "p4/manifest.json")
        .ok_or_else(|| "P4 pack manifest is missing".to_string())?;
    let value: Value = serde_json::from_slice(
        &std::fs::read(&manifest.source_path)
            .map_err(|error| format!("read P4 pack manifest failed: {error}"))?,
    )
    .map_err(|error| format!("parse P4 pack manifest failed: {error}"))?;
    value
        .get("packId")
        .and_then(Value::as_str)
        .filter(|value| !value.is_empty())
        .map(str::to_string)
        .ok_or_else(|| "P4 pack manifest does not contain packId".to_string())
}

/// A complete P4 raw image: 4 KiB header + frame table + H.264 data.
/// This is byte-for-byte the layout the firmware writes into a flash slot,
/// reused here so gallery assets can be staged directly onto the TF card.
#[derive(Debug, Clone)]
pub struct P4RawImage {
    pub pack_id: String,
    pub bytes: Vec<u8>,
    pub checksum: String,
}

pub(super) fn build_p4_raw_image(
    assets: &[AppearanceAssetEntry],
) -> Result<P4RawImage, String> {
    const HEADER_BYTES: u32 = 4096;
    const ENTRY_OFFSET: usize = 88;
    const ENTRY_BYTES: usize = 24;
    const MAX_FILES: usize = 32;

    let pack_id = p4_pack_id_from_assets(assets)?;
    if pack_id.len() != 64
        || !pack_id.bytes().all(|byte| byte.is_ascii_digit() || (b'a'..=b'f').contains(&byte))
    {
        return Err("P4 pack manifest has an invalid packId".to_string());
    }
    let mut videos: Vec<&AppearanceAssetEntry> = assets
        .iter()
        .filter(|asset| {
            asset.device_path.ends_with(".h264") || asset.device_path.ends_with(".mjpg")
        })
        .collect();
    videos.sort_by(|left, right| left.device_path.cmp(&right.device_path));
    if videos.is_empty() {
        return Err("P4 pack has no video frames to write to the TF card".to_string());
    }
    if videos.len() > MAX_FILES {
        return Err(format!(
            "P4 pack has {} video files; the raw format allows {MAX_FILES}",
            videos.len()
        ));
    }

    let mut body: Vec<u8> = Vec::new();
    let mut entries: Vec<(u64, u32, u32, u64)> = Vec::with_capacity(videos.len());
    let mut cursor = HEADER_BYTES;
    for asset in videos {
        let bytes = std::fs::read(&asset.source_path).map_err(|error| {
            format!(
                "read P4 raw asset failed {}: {error}",
                asset.source_path.display()
            )
        })?;
        if bytes.is_empty() || bytes.len() > u32::MAX as usize {
            return Err(format!(
                "P4 raw asset has an unsupported size: {}",
                asset.source_path.display()
            ));
        }
        while cursor % 4 != 0 {
            body.push(0);
            cursor += 1;
        }
        let offset = cursor;
        let checksum = u64::from_str_radix(&asset_checksum_hex(&bytes), 16)
            .map_err(|error| format!("P4 raw asset checksum error: {error}"))?;
        let path_hash = fnv1a64_update(FNV1A64_OFFSET, asset.device_path.as_bytes());
        body.extend_from_slice(&bytes);
        cursor = cursor
            .checked_add(bytes.len() as u32)
            .ok_or_else(|| "P4 raw image is too large".to_string())?;
        entries.push((path_hash, offset, bytes.len() as u32, checksum));
    }

    let mut image = vec![0xff_u8; HEADER_BYTES as usize];
    image[..8].copy_from_slice(b"P4RAW01\0");
    image[8..12].copy_from_slice(&1u32.to_le_bytes());
    image[12..16].copy_from_slice(&(entries.len() as u32).to_le_bytes());
    image[16..20].copy_from_slice(&cursor.to_le_bytes());
    image[20..24].copy_from_slice(&0u32.to_le_bytes());
    image[24..88].copy_from_slice(pack_id.as_bytes());
    for (index, (path_hash, offset, size, checksum)) in entries.iter().enumerate() {
        let base = ENTRY_OFFSET + index * ENTRY_BYTES;
        image[base..base + 8].copy_from_slice(&path_hash.to_le_bytes());
        image[base + 8..base + 12].copy_from_slice(&offset.to_le_bytes());
        image[base + 12..base + 16].copy_from_slice(&size.to_le_bytes());
        image[base + 16..base + 24].copy_from_slice(&checksum.to_le_bytes());
    }
    image.extend_from_slice(&body);
    let checksum = asset_checksum_hex(&image);
    Ok(P4RawImage {
        pack_id,
        bytes: image,
        checksum,
    })
}
