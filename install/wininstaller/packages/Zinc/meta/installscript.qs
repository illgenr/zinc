var uninstallRoots = [
    "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
    "HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
    "HKEY_LOCAL_MACHINE\\Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"
];

// Compares dotted version strings numerically: -1 if a < b, 0 if equal, 1 if a > b.
function compareVersions(a, b)
{
    var pa = String(a).split(".");
    var pb = String(b).split(".");
    for (var i = 0; i < Math.max(pa.length, pb.length); ++i) {
        var na = parseInt(pa[i] || "0", 10) || 0;
        var nb = parseInt(pb[i] || "0", 10) || 0;
        if (na !== nb)
            return na < nb ? -1 : 1;
    }
    return 0;
}

// Parses `reg query` output into [{ key, values: { name: data } }].
function parseRegQuery(output)
{
    return String(output).split(/\r?\n/).reduce(function(entries, line) {
        if (line.indexOf("HKEY_") === 0) {
            entries.push({ key: line.trim(), values: {} });
        } else if (entries.length > 0) {
            var match = /^\s+(.+?)\s{4}(REG_\w+)\s{4}(.*)$/.exec(line);
            if (match)
                entries[entries.length - 1].values[match[1]] = match[3].trim();
        }
        return entries;
    }, []);
}

function regQuery(args)
{
    var result = installer.execute("reg", ["query"].concat(args));
    return result && result[1] === 0 ? parseRegQuery(result[0]) : [];
}

// Every registered Zinc install whose maintenance tool still exists.
function findExistingInstalls()
{
    return uninstallRoots
        .map(function(root) { return regQuery([root, "/s", "/f", "Zinc", "/d", "/e"]); })
        .reduce(function(all, entries) { return all.concat(entries); }, [])
        .map(function(entry) { return regQuery([entry.key])[0]; })
        .filter(function(entry) {
            return entry
                && entry.values.DisplayName === "Zinc"
                && entry.values.Publisher === "Zinc Notes"
                && entry.values.InstallLocation;
        })
        .map(function(entry) {
            var location = entry.values.InstallLocation.replace(/\\/g, "/");
            return {
                version: entry.values.DisplayVersion || "0",
                location: location,
                maintenanceTool: location + "/maintenancetool.exe"
            };
        })
        .filter(function(install) { return installer.fileExists(install.maintenanceTool); });
}

function abortInstaller(message)
{
    installer.setDefaultPageVisible(QInstaller.TargetDirectory, false);
    installer.setDefaultPageVisible(QInstaller.ReadyForInstallation, false);
    installer.setDefaultPageVisible(QInstaller.ComponentSelection, false);
    installer.setDefaultPageVisible(QInstaller.StartMenuSelection, false);
    installer.setDefaultPageVisible(QInstaller.PerformInstallation, false);
    installer.setDefaultPageVisible(QInstaller.LicenseCheck, false);
    installer.setValue("RunProgram", "");
    installer.setValue("FinishedText", "<font color='red' size=3>" + message + "</font>");
    // There is no gui when the in-app updater runs the installer unattended.
    if (gui)
        gui.clickButton(buttons.NextButton);
}

function purgeInstall(install)
{
    console.log("Purging Zinc " + install.version + " at " + install.location);
    installer.execute(install.maintenanceTool, ["purge", "-c"]);
    return !installer.fileExists(install.maintenanceTool);
}

// Purges older or same-version installs; refuses to touch a newer one.
function handleExistingInstalls()
{
    var newVersion = component.value("Version");
    var installs = findExistingInstalls();
    var newer = installs.filter(function(install) {
        return compareVersions(install.version, newVersion) > 0;
    });

    if (newer.length > 0) {
        var message = qsTr("A newer version of Zinc (%1) is installed in %2. "
            + "Uninstall it manually before installing Zinc %3.")
            .arg(newer[0].version).arg(newer[0].location).arg(newVersion);
        QMessageBox.critical("zinc.newer.installed", qsTr("Newer version installed"), message, QMessageBox.Ok);
        abortInstaller(message);
        return;
    }

    if (installs.length === 0)
        return;

    var summary = installs.map(function(install) {
        return qsTr("Zinc %1 in %2").arg(install.version).arg(install.location);
    }).join("<br>");
    var answer = QMessageBox.question("zinc.purge.existing", qsTr("Existing installation found"),
        qsTr("The following installation will be removed before installing Zinc %1:<br>%2<br><br>"
            + "Your notes are stored separately and will not be affected. Continue?")
            .arg(newVersion).arg(summary),
        QMessageBox.Yes | QMessageBox.No);
    if (answer !== QMessageBox.Yes) {
        abortInstaller(qsTr("Installation cancelled. The existing installation was left unchanged."));
        return;
    }

    var failed = installs.filter(function(install) { return !purgeInstall(install); });
    if (failed.length > 0) {
        var failMessage = qsTr("Could not remove Zinc %1 from %2. Uninstall it manually and run this installer again.")
            .arg(failed[0].version).arg(failed[0].location);
        QMessageBox.critical("zinc.purge.failed", qsTr("Uninstall failed"), failMessage, QMessageBox.Ok);
        abortInstaller(failMessage);
        return;
    }

    // Reinstall where the user had it.
    installer.setValue("TargetDir", installs[0].location);
}

function Component()
{
    if (installer.isInstaller() && systemInfo.productType === "windows")
        handleExistingInstalls();
}

Component.prototype.createOperations = function()
{
    component.createOperations();

    if (systemInfo.productType === "windows") {
        component.addOperation(
            "CreateShortcut",
            "@TargetDir@/zinc.exe",
            "@StartMenuDir@/Zinc.lnk",
            "workingDirectory=@TargetDir@",
            "iconPath=@TargetDir@/zinc.exe",
            "iconId=0",
            "description=Launch Zinc"
        );
    }
}
