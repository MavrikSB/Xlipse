// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.IOException;





final class ShaderPrecompile {
    static final String ENV = "REIMS_VGPU_PRECOMPILE";

    private ShaderPrecompile() {}

    static File dir(File gpuDir) {
        return new File(gpuDir, "precompile");
    }


    static void start(File dir) {
        dir.mkdirs();
        try {
            new File(dir, "force").createNewFile();
        } catch (IOException ignored) {

        }
    }
}
