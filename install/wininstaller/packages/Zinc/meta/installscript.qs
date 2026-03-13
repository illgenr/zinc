function Component()
{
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
