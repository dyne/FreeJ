// Exercise the interpreter and bundled internationalization data.
const formatter = new Intl.NumberFormat("en-US", { minimumFractionDigits: 1 });
if (formatter.format(1234.5) !== "1,234.5") {
    throw new Error("Unexpected Intl output");
}
Array.from({ length: 7 }, (_, index) => index * 2)
    .reduce((sum, value) => sum + value, 0);
