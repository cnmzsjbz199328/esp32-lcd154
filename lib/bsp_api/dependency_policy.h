/**
 * dependency_policy.h  –  Module Dependency Policy
 *
 * Documents and enforces the allowed dependency directions
 * in the ESP32 Ecosystem architecture.
 *
 * Dependency DAG (allowed directions only):
 *
 *   src/main.cpp
 *       │
 *       ├──▶ lib/bsp_api/      (BSP abstract interface)
 *       ├──▶ lib/bsp_core/     (shared implementations)
 *       └──▶ lib/ecosystem_ble/ (BLE transport)
 *              │
 *              ├──▶ lib/ecosystem_protocol/ (protocol constants)
 *              ├──▶ lib/bsp_api/           (via bsp.h)
 *              └──▶ lib/nvs_settings/      (persistent config)
 *
 *   boards/<board>/board.cpp
 *       │
 *       ├──▶ lib/bsp_api/      (implements the interface)
 *       └──▶ lib/bsp_core/     (shared utilities)
 *
 * PROHIBITED dependencies:
 *   - lib/ecosystem_ble/  MUST NOT include board-specific headers directly
 *   - lib/bsp_core/       MUST NOT include lib/ecosystem_ble/
 *   - boards/<board>/     MUST NOT include other boards
 *   - lib/ecosystem_protocol/ MUST NOT include any other lib/
 *
 * The BSP API layer (bsp.h) acts as the dependency firewall.
 * BLE module calls bsp_*() functions via the C ABI; it never
 * needs to know about display drivers, I2C peripherals, or pin maps.
 */

#ifndef DEPENDENCY_POLICY_H
#define DEPENDENCY_POLICY_H

/* Compile-time guard: if a board header accidentally gets included
 * from a library that shouldn't depend on it, this will fire. */
#if defined(_IN_ECOSYSTEM_BLE_) && defined(BSP_PIN_AMOLED_CS)
#error "ecosystem_ble must not include board-specific pin headers directly"
#endif

#if defined(_IN_ECOSYSTEM_PROTOCOL_) && defined(BSP_BOARD_ID)
#error "ecosystem_protocol must not depend on BSP layer"
#endif

#endif /* DEPENDENCY_POLICY_H */
