// ECMAScript library features the BiwaScheme core uses that QJSEngine (Qt 6.10) lacks.
// Evaluated first, inside the same function scope as the core and the bootstrap, in a
// fresh engine per run. Keep this list minimal and covered by zinc_extension_tests.

if (typeof String.prototype.replaceAll !== "function") {
  Object.defineProperty(String.prototype, "replaceAll", {
    configurable: true,
    writable: true,
    value: function (pattern, replacement) {
      if (pattern instanceof RegExp) {
        if (!pattern.global)
          throw new TypeError("replaceAll must be called with a global RegExp");
        return this.replace(pattern, replacement);
      }
      const target = String(pattern);
      if (typeof replacement === "function") {
        return this.split(target).reduce(function (acc, part, i) {
          return i === 0 ? part : acc + replacement(target) + part;
        }, "");
      }
      return this.split(target).join(String(replacement));
    },
  });
}
