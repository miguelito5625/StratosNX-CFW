# Complementos del CFW y Sysmódulos (Mission Control y Ultrahand)

Este archivo documenta la reactivación y configuración compatible de complementos del CFW en Horizon OS `23.0.1` / Atmosphère `1.12.2`.

---

## Registro Cronológico Detallado

### C-19 — Reactivación de Mission Control (`v0.16.1`, FW `23.0.1`) y Ultrahand (`nx-ovlloader v2.0.3`) en `SD_card_root\` y `F:\` (2026-11-24 22:35)
- **Componente:** `atmosphere/contents/010000000000bd00/`, `atmosphere/exefs_patches/{bluetooth_patches,btm_patches,hid_patches}/`, `config/MissionControl/` y `atmosphere/contents/420000000007E51A/flags/boot2.flag`.
- **Cambios aplicados (sin alterar `package3`, `system_settings.ini`, `4200000000000562` ni `xci_loader*.nro`):**
  1. **Mission Control `v0.16.1-master-47e5d82e` oficial (`ndeadly/MissionControl`, soporte nativo Horizon OS `23.0.1` / Atmosphère `1.12.2`):**
     - Instalado en `SD_card_root\` y `F:\`: `atmosphere/contents/010000000000bd00/exefs.nsp` (`195,248 B`, `SHA256: d80fcff737b077caf8df6ad63ca05d752b2f5c9c40995c5e6d44adcc73a0d9e1`, `boot2.flag=True`), `mitm.lst`, `toolbox.json`, `bluetooth_patches` (`33` IPS), `btm_patches` (`31` IPS), `hid_patches` (`27` IPS) y `config/MissionControl/missioncontrol.ini.template`.
  2. **Ultrahand / `nx-ovlloader v2.0.3` (`420000000007E51A`, `exefs.nsp = 24,880 B`):**
     - Recreado `atmosphere/contents/420000000007E51A/flags/boot2.flag` tanto en `SD_card_root\` como en `F:\`.
     - Verificado que `F:\config\ultrahand\config.ini` **no** contiene `custom_overlay_memory_MB=10` (mantiene consumo seguro en `pool_partition = 2` junto al sysmódulo `4200000000000562` de `896 KB`).
- **Verificación final en `F:\`:**
  - Sysmódulos activos (`boot2.flag=True`): `010000000000bd00` (Mission Control `v0.16.1`), `420000000007E51A` (`nx-ovlloader v2.0.3` / Ultrahand), `4200000000000562` (XCI Loader) y `420000000000000B` (`sys-patch`).
  - Binarios intactos en `F:\`: `package3` (`54dbc24dc4b75a16...`), `4200000000000562\exefs.nsp` (`be2231c2b2414e87...`), `xci_loader.nro` (`48cc310cf41a67a5...`).
- **Estado:** Instalado, sincronizado y verificado con SHA-256 idéntico entre `SD_card_root\` y `F:\`; validado en consola en Prueba 16 (arranque limpio con `HOS 23.0.1`, `0` fatal reports, banner `SYSMODULO XCI LOADER OK`).
