// The texts in a new add-on for Blur. They are for the one who goes on working on it: what each file is for, and an example for
// what isn't there yet.

#include "AddOnTexts.hpp"

#include <algorithm>
#include <format>
#include <string_view>

namespace viewer::games::blur {

namespace {

constexpr std::string_view kReadme = R"({name}

An add-on car for Blur, made from {origin} with 26Viewer.
The plugin BlurAddOns brings it into the game: https://github.com/C6G3/BlurAddOns

{notes}WHAT IS IN THIS FOLDER

{files}
26Viewer opens all of them. The files that end in .bin and .loc are tables: open one, and F4 lets you change what is in it.
Pictures and 3D models can be replaced there, too.

An .ini in which every line begins with a ; does nothing yet, and a folder with only a README.txt in it neither. Both say what they are
for. You can delete what you don't need: the car is then as all others are.

  To switch the car off:         put a _ in front of the name of this folder.
  To make a single file of it:   26Viewer, Tools > Addon Tools, Pack. That is the way to give it to somebody.
)";

constexpr std::string_view kAddOns = R"(; What the plugin BlurAddOns has to know about this car when you play with others in a local network.

; They see this car of the game when they don't have the plugin.
StandIn={standIn}
; 1: whoever has the plugin sees, feels and hears your car while you play together. 0: he sees the one above, too.
Share=1
)";

constexpr std::string_view kCamera = R"(; Where the views of the plugin BlurAdvancedCamera are in this car: https://github.com/C6G3/BlurAdvancedCamera
; Whoever hasn't got that plugin doesn't need this file. It counts until the player moves a camera himself.
;
; To find the numbers, move the camera in the game (C changes the view, the right mouse button and the wheel move it). The plugin writes them
; into [game folder]\scripts\BlurAdvancedCamera.ini, under this car's name. Take away the ; in front of a line, and it counts.

[Car]
; The driver's eyes, in metres from where they are otherwise: right, up, forward.
{interior}
; The view from further away, and the one from close up: how far away, where 1 is the game's own camera, and how many metres higher.
;Far=1.6 0.15
;Close=0.74 0
)";

constexpr std::string_view kTriggers = R"(; What one can open and click on this car, for the plugin BlurTriggers: https://github.com/C6G3/BlurTriggers
; Whoever hasn't got that plugin doesn't need this file. Doors, bonnet, boot, windows and mirrors work without a word in here, if the 3D model has them
; as parts of their own. Only what is different in this car has to be said, and what comes in addition.
;
; Every line that can be in a section is explained in [game folder]\scripts\BlurTriggers.ini. Places are in metres from the middle of the car:
; to the right, up, forward.
{triggers}
; Where one takes hold of the left door, from outside and from the driver's seat:
;
;[Trigger Left door]
;Point=-0.95 0.32 -0.17
;PointInside=-0.74 0.45 0.45

; A roof that a clip in the folder "animations" opens and shuts, with a sound from the folder "audio":
;
;[Trigger Roof]
;Part=Wing Top
;Text=Open roof | Close roof
;Clip=roof.cycle
;Function=open

; A button in the cabin that runs a function of a script in the folder "lua":
;
;[Trigger Horn]
;Point=-0.35 0.45 0.60
;View=inside
;Reach=0.05
;Size=0.6
;Text=Horn
;Script=buttons.lua
;Function=horn
)";

constexpr std::string_view kCef = R"(; Which dials and displays of this car are live, for the plugin BlurCef: https://github.com/C6G3/BlurCEF
; Whoever hasn't got that plugin doesn't need this file.
;
; A display is a picture in the 3D model that shows a web page instead. The page is in the folder BlurCef next to this file. Take away the ; in
; front of the lines below, and give them the names of your picture and your page.

;[Screen Dashboard]
; The picture of the 3D model that comes to life. 26Viewer lists them: open the .model, then Textures.
;Texture=dashboard
; The page it shows, a file in the folder BlurCef.
;Page=dash.html
; How many pixels the page has, and how many pictures per second.
;Size=1024 1024
;Rate=30
; How much it glows. 1 is as in the page, 2 twice as bright.
;Brightness=1
; A script in the folder "lua" whose functions the page can call.
;Script=dash.lua
)";

constexpr std::string_view kAudio = R"(THE SOUNDS OF THIS CAR

showroom.wav is how it revs when one chooses it in the showroom.{showroom} Put a recording of your own in its place, under the same name.

{engine}Other .wav files are for its doors, motors and buttons. BlurTriggers.ini and the scripts in the folder "lua" play them by their names. One
that is called like a sound of BlurTriggers takes its place in this car:

  door open.wav    door close.wav    bonnet open.wav    bonnet close.wav    boot open.wav    boot close.wav
  window.wav       small motor.wav   click.wav

They have to be .wav files with 16 bits. Up to 2 MB each, other players in your local network hear them, too.
)";

constexpr std::string_view kAnimations = R"(MOVEMENTS OF THIS CAR'S PARTS

This folder is for clips: .cycle files, the game's own kind of animation. A clip moves parts by the names they have in the 3D model, such as
e_Wing_Top, each in its own way: a roof that lifts, slides back and lies down, for example. 26Viewer plays them: open the 3D model and choose the
clip. They are made in Blender: https://github.com/C6G3/Blender-Blur-Import-export says how.

A click plays a clip, with these lines in BlurTriggers.ini:

  [Trigger Roof]
  Part=Wing Top
  Text=Open roof | Close roof
  Clip=roof.cycle
  Function=open

In a script it is car.animate("roof.cycle"). This needs the plugins BlurTriggers 0.4 and BlurAddOns 0.14, or newer ones.
)";

constexpr std::string_view kLua = R"(THE SCRIPTS OF THIS CAR

Every .lua file in this folder runs while you drive the car, with the plugin BlurScriptHook 0.12 or newer. A _ in front of its name switches it off.

BlurTriggers.ini (Script= and Function=) and the pages in the folder BlurCef can call the functions in it:

  function horn()
      car.sound("horn.wav")
  end

  function roof(part, event, amount)
      car.animate("roof.cycle", nil, 2.5, "roof motor.wav")
  end

All functions there are, with examples: https://c6g3.github.io/BlurScriptHook/
Such a script can look at the race and change how the car is driven. Menus, the profile, the network and files are out of its reach.
)";

constexpr std::string_view kPages = R"(THE PAGES ON THIS CAR'S DISPLAYS

This folder is for web pages (.html) and all that belongs to them: .css, .js, pictures, fonts. The plugin BlurCef shows them on dials and displays.
BlurCef.ini, next to this folder, says which one goes where.

A page gets the numbers of the car by itself:

  <div id="speed"></div>
  <script>
      // car.speed is in metres per second; times 3.6 that is km/h, times 2.237 mph.
      BlurCef.on("car", car => { document.getElementById("speed").textContent = Math.round(car.speed * 3.6); });
  </script>

Everything there is, with examples: https://c6g3.github.io/BlurScriptHook/#helpers
Pages have no internet: what they need has to lie in here.
)";

std::string filled(std::string_view text, const std::vector<std::pair<std::string_view, std::string>>& values)
{
    std::string out;
    for (std::size_t at = 0; at < text.size();) {
        bool found = false;
        for (const auto& [name, value] : values)
            if (text.substr(at).starts_with("{") && text.substr(at + 1).starts_with(name) && text.substr(at + 1 + name.size()).starts_with("}")) {
                out += value;
                at += name.size() + 2;
                found = true;
                break;
            }
        if (!found)
            out += text[at++];
    }
    return out;
}

/// The list of what is in the add-on, in two columns.
std::string listOfFiles(const std::string& key, bool hasOwnSounds)
{
    std::vector<std::pair<std::string, std::string_view>> files{
        {key + ".bin", "the car: class, the bars in the menu, top speed, wheels, hinges, exhausts, when parts come off"},
        {key + " handling.bin", "how it drives: weight, engine, gears, tyres, suspension"},
        {key + " look.bin", "its colour, and what its glass is like"},
        {key + " flares.bin", "how its lamps glow"},
        {"loc\\" + key + ".loc", "its name and its maker's"},
        {"ui\\data\\" + key + ".bpr", "its picture for the menus, and its maker's logo"},
        {"models\\vehicles\\" + key + ".model", "the 3D model"},
        {"models\\vehicles\\wheels\\" + key + ".model", "the front of its rims"},
        {"audio", "its sounds"},
        {"animations", "movements of its parts, a roof that opens for example"},
        {"lua", "scripts"},
        {"BlurCef", "web pages for its dials and displays"},
        {"", ""},
        {"BlurAddOns.ini", "what other players see who don't have the plugin"},
        {"BlurAdvancedCamera.ini", "where the driver's eyes are"},
        {"BlurTriggers.ini", "what one can open and click on it"},
        {"BlurCef.ini", "which of its displays show a page"}};
    if (hasOwnSounds)
        files.insert(files.begin() + 4, {{key + " sound.bin", "which sounds of its own it has"}, {key + " sound wiring.bin", "what they depend on: revs, gas, speed"}});
    std::size_t width = 0;
    for (const auto& [name, what] : files)
        width = std::max(width, name.size());
    std::string out;
    for (const auto& [name, what] : files)
        out += name.empty() ? "\n" : std::format("  {:<{}}  {}\n", name, width, what);
    return out;
}

std::string withLinesOfWindows(std::string_view text)
{
    std::string out;
    for (const char c : text)
        out += c == '\n' ? std::string("\r\n") : std::string(1, c);
    return out;
}

} // namespace

std::vector<std::pair<std::string, std::string>> addOnTexts(const AddOnCarFacts& car)
{
    std::string notes;
    for (const std::string& note : car.notes)
        notes += "- " + note + ".\n";
    std::string engine = car.hasOwnSounds ? "What one hears of it in a race is in this folder, too: the banks of sounds (.baf), what is played when (dat), and a list of both (.wbl).\n\n" : "";
    if (!car.engine.empty())
        engine += "In a race it sounds like the engine " + car.engine + ", which is in everybody's game. {key}.bin says so (vehicleAudioEntity).\n\n";
    const std::vector<std::pair<std::string_view, std::string>> values{
        {"name", car.name},
        {"key", car.key},
        {"origin", car.origin},
        {"standIn", car.standIn},
        {"files", listOfFiles(car.key, car.hasOwnSounds)},
        {"notes", notes.empty() ? "" : "GOOD TO KNOW\n\n" + notes + "\n"},
        {"interior", car.interior.empty() ? ";Interior=0 0.05 0.1" : "Interior=" + car.interior},
        {"triggers", car.triggers.empty() ? "" : "\n" + car.triggers},
        {"showroom", car.rev.empty() ? "" : " This one is made of " + car.rev + "."},
        {"engine", filled(engine, {{"key", car.key}})},
    };
    std::vector<std::pair<std::string, std::string>> texts;
    for (const auto& [path, text] : std::initializer_list<std::pair<const char*, std::string_view>>{{"README.txt", kReadme},
                                                                                                   {"BlurAddOns.ini", kAddOns},
                                                                                                   {"BlurAdvancedCamera.ini", kCamera},
                                                                                                   {"BlurTriggers.ini", kTriggers},
                                                                                                   {"BlurCef.ini", kCef},
                                                                                                   {"audio/README.txt", kAudio},
                                                                                                   {"animations/README.txt", kAnimations},
                                                                                                   {"lua/README.txt", kLua},
                                                                                                   {"BlurCef/README.txt", kPages}})
        texts.emplace_back(path, withLinesOfWindows(filled(text, values)));
    return texts;
}

} // namespace viewer::games::blur
