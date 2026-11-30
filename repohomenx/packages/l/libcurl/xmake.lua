package("libcurl")
    set_homepage("https://curl.se/")
    set_description("libcurl for Nintendo Switch (devkitPro portlibs with libnx/mbedtls syslinks)")
    set_license("MIT")

    on_fetch(function(package)
        local devkitpro = os.getenv("DEVKITPRO") or "/opt/devkitpro"
        local portlibs = path.join(devkitpro, "portlibs", "switch")
        if not os.isfile(path.join(portlibs, "lib", "libcurl.a")) then
            return nil
        end
        return {
            version = "7.69.1",
            includedirs = { path.join(portlibs, "include") },
            linkdirs = { path.join(portlibs, "lib"), path.join(devkitpro, "libnx", "lib") },
            links = { "curl" },
            syslinks = { "mbedtls", "mbedx509", "mbedcrypto", "z", "nx" }
        }
    end)
package_end()
