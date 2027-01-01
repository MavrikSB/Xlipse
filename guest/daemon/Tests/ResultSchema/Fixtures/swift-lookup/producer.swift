// SPDX-License-Identifier: GPL-3.0-or-later
func sameFile() -> [String: Any] { return ["file": 1] }
func viaSameFile() -> [String: Any] { return sameFile() }
func viaModule() -> [String: Any] { return moduleOnly() }
func viaRepo() -> [String: Any] { return repoOnly() }
func viaIcli() -> [String: Any] { return icliOnly() }
func viaShadow() -> [String: Any] { return shadowed() }
func viaTwins() -> [String: Any] { return twins() }
func viaMissing() -> [String: Any] { return nowhere() }
