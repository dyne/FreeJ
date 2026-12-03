include("osc-config.js");
var retired = open_show("osc-lifecycle.js");
if (!retired || unload_show(retired)) throw "OSC child did not retire itself";

var driver = new TriggerController(), replacement, delivered = false;
driver.frame = function () {
    if (!replacement) {
        replacement = new OscController(server);
        replacement.packet = function (sequence) {
            echo("replay: replacement " + sequence);
            delivered = true;
        };
        replacement.add_method("/packet", "i", "packet");
        if (!register_controller(replacement)) throw "replacement registration failed";
        replacement.start();
        replacement.send_to("127.0.0.1", peer);
        replacement.send("/replay/rebound", "");
    } else if (delivered) {
        echo("replay: OSC unload complete");
        quit();
    }
};
if (!register_controller(driver)) throw "driver registration failed";
