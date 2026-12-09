/** This file is intended solely for being parsed by JSDoc
    to produce documentation for the FreeJ's Javascript API
    it is not a script you can run into FreeJ
    it is not intended to be an example of good JavaScript OO-programming,
    nor is it intended to fulfill any specific purpose apart from generating documentation

    @author Jaromil
    @version 0.8
*/

///////////////////////////////////////////////////
// GEOMETRY LAYER

/** The Geometry Layer constructor is used to create new instances of this layer
    @class The Geometry Layer lets you draw geometrical forms and
    shapes on its surface, as a vectorial drawing tool for programmers.
    This layer is well optimized for speed and good rendering.
    @author Andreas Schiffler (SDL_gfx), Jaromil
    @constructor
    @returns a new allocated Geometry Layer
*/
function GeometryLayer() { };
GeometryLayer.prototype		= new Layer();

/** Clears all the layer with the currently selected color */
function clear() { };
GeometryLayer.prototype.clear = clear;

/** Set the current color to a new value.
    This method accepts arguments in various ways:
    a single value is treated as a hexadecimal triplet (like in web pages) so you can use 0xFFEEDD;
    3 arguments are treated like an Red, Green and Blue triplet;
    4 arguments are treated like Red, Green, Blue and Alpha channel for opacity.
    @param {double} hex_color hexadecimal value in RGB format (or more arguments...) */
function color() { };
GeometryLayer.prototype.color = color;

/** Draw a pixel at x,y position with currently selected color.
    @param {int} x horizontal position, from left to right
    @param {int} y vertical position, from up to down */
function pixel(x, y) { };
GeometryLayer.prototype.pixel = pixel;

/** Draw an horizontal line from position x1,y tracing until x2 position.
    Lenght of the line will be then x2-x1.
    @param {int} x1 horizontal position at start of the line
    @param {int} x2 horizontal position at end of the line
    @param {int} y vertical position of the line */
function hline(x1,x2,y) { };
GeometryLayer.prototype.hline = hline;

/** Draw an vertical line from position x,y1 tracing until y2 position.
    Lenght of the line will be then y2-y1.
    @param {int} x horizontal position of the line
    @param {int} y1 vertical position at start of the line
    @param {int} y2 vertical position at end of the line */
function vline(x,y1,y2) { };
GeometryLayer.prototype.vline = vline;

/** Draw a rectangle.
    @param {int} x1 horizontal position of upper-left vertex
    @param {int} y1 vertical position of upper-left vertex
    @param {int} x2 horizontal position of lower-right vertex
    @param {int} y2 vertical position of lower-right vertex */
function rectangle(x1, y1, x2, y2) { };
GeometryLayer.prototype.rectangle = rectangle;

/** Draw a rectangle filled with currently selected color
    @param {int} x1 horizontal position of upper-left vertex
    @param {int} y1 vertical position of upper-left vertex
    @param {int} x2 horizontal position of lower-right vertex
    @param {int} y2 vertical position of lower-right vertex */
function rectangle_fill(x1, y1, x2, y2) { };
GeometryLayer.prototype.rectangle_fill = rectangle_fill;

/** Draw a line between two vertex.
    @param {int} x1 horizontal position of first vertex
    @param {int} y1 vertical position of first vertex
    @param {int} x2 horizontal position of second vertex
    @param {int} y2 vertical position of second vertex */
function line(x1, y1, x2, y2) { };
GeometryLayer.prototype.line = line;

/** Draw a smoothed line between two vertex.
    Antialias is used to blend the line contour
    @param {int} x1 horizontal position of first vertex
    @param {int} y1 vertical position of first vertex
    @param {int} x2 horizontal position of second vertex
    @param {int} y2 vertical position of second vertex */
function aaline(x1, y1, x2, y2) { };
GeometryLayer.prototype.aaline = aaline;

/** Draw a circle given the coordinate of it center and its radius.
    @param {int} x horizontal position of the center
    @param {int} y vertical position of the center
    @param {int} radius lenght in pixels */
function circle(x, y, radius) { };
GeometryLayer.prototype.circle = circle;

/** Draw a smoothed circle given the coordinate of it center and its radius.
    Antialias is used to blend the circle contour.
    @param {int} x horizontal position of the center
    @param {int} y vertical position of the center
    @param {int} radius lenght in pixels */
function aacircle(x, y, radius) { };
GeometryLayer.prototype.aacircle = aacircle;

/** Draw a filled circle given the coordinate of it center and its radius.
    Current color is used to fill.
    @param {int} x horizontal position of the center
    @param {int} y vertical position of the center
    @param {int} radius lenght in pixels */
function circle_fill(x, y, radius) { };
GeometryLayer.prototype.circle_fill = circle_fill;

/** Draw an ellipse.
    Given the coordinates of its center, of its horizontal and vertical radius, an ellipse is drawn.
    @param {int} x horizontal position of the center
    @param {int} y vertical position of the center
    @param {int} r_x lenght of horizontal radius
    @param {int} r_y lenght of vertical radius */
function ellipse(x, y, r_x, r_y) { };
GeometryLayer.prototype.ellipse = ellipse;

/** Draw an smoothed ellipse.  Given the coordinates of its center, of
    its horizontal and vertical radius, an antialiased ellipse is
    drawn.
    @param {int} x horizontal position of the center
    @param {int} y vertical position of the center
    @param {int} r_x lenght of horizontal radius
    @param {int} r_y lenght of vertical radius */
function aaellipse(x, y, r_x, r_y) { };
GeometryLayer.prototype.aaellipse = aaellipse;

/** Draw a filled ellipse.  Given the coordinates of its center, of
    its horizontal and vertical radius, an ellipse is drawn and filled
    with the current color.
    @param {int} x horizontal position of the center
    @param {int} y vertical position of the center
    @param {int} r_x lenght of horizontal radius
    @param {int} r_y lenght of vertical radius */
function ellipse_fill(x, y, r_x, r_y) { };
GeometryLayer.prototype.ellipse_fill = ellipse_fill;

/** Draw a pie. Given the coordinates of its center, of its radius, of
 * its start and end degrees, a pie is drawn (the uncompleted circle
 * with an angle left open, like the pacman character...)
 @param {int} x horizontal position of the center
 @param {int} y vertical position of the center
 @param {int} radius lenght of radius
 @param {int} start degree (0-360)
 @param {int} end degree (0-360) */
function pie(x, y, radius, start, end) { };
GeometryLayer.prototype.pie = pie;

/** Draw a filled pie. Given the coordinates of its center, of its
 * radius, of its start and end degrees, a pie is drawn and filled
 * with the current color.
 @param {int} x horizontal position of the center
 @param {int} y vertical position of the center
 @param {int} radius lenght of radius
 @param {int} start degree (0-360)
 @param {int} end degree (0-360) */
function pie_fill(x, y, radius, start, end) { };
GeometryLayer.prototype.pie_fill = pie_fill;

/** Draw a triangle. Given the coordinates of 3 vertices a triangle
    is drawn joining all of them.
    @param {int} x1 horizontal position of first vertex
    @param {int} y1 vertical position of first vertex
    @param {int} x2 horizontal position of second vertex
    @param {int} y2 vertical position of second vertex
    @param {int} x3 horizontal position of third vertex
    @param {int} y3 vertical position of third vertex */
function trigon() { };
GeometryLayer.prototype.trigon = trigon;

/** Draw a smoothed triangle. Given the coordinates of 3 vertices an
    antialiased triangle is drawn joining all of them.
    @param {int} x1 horizontal position of first vertex
    @param {int} y1 vertical position of first vertex
    @param {int} x2 horizontal position of second vertex
    @param {int} y2 vertical position of second vertex
    @param {int} x3 horizontal position of third vertex
    @param {int} y3 vertical position of third vertex */
function aatrigon() { };
GeometryLayer.prototype.aatrigon = aatrigon;

/** Draw a filled triangle. Given the coordinates of 3 vertices a
    triangle is drawn joining all of them and then filled with the
    current color.
    @param {int} x1 horizontal position of first vertex
    @param {int} y1 vertical position of first vertex
    @param {int} x2 horizontal position of second vertex
    @param {int} y2 vertical position of second vertex
    @param {int} x3 horizontal position of third vertex
    @param {int} y3 vertical position of third vertex */
function trigon_fill() { };
GeometryLayer.prototype.trigon_fill = trigon_fill;

/** Draw consecutive segments of an open contour. Coordinates are integers
    from -32768 to 32767 in layer-local pixels. Drawing clips to the layer.
    The contour methods require own data entries in the point and pair
    arrays. Argument errors leave the pixels unchanged.
    @param {Array} points 2 to 1024 dense [x, y] pairs
    @param {number} [color] packed 0xRRGGBBAA, defaults to the current color
    @throws {Error} invalid arguments or native drawing failure */
function polyline(points, color) { };
GeometryLayer.prototype.polyline = polyline;

/** Draw an outline with a closing segment from the last point to the first.
    Coordinates and clipping follow polyline.
    @param {Array} points 3 to 1024 dense [x, y] pairs
    @param {number} [color] packed 0xRRGGBBAA, defaults to the current color
    @throws {Error} invalid arguments or native drawing failure */
function polygon(points, color) { };
GeometryLayer.prototype.polygon = polygon;

/** Fill a closed polygon. Coordinates and clipping follow polyline.
    @param {Array} points 3 to 1024 dense [x, y] pairs
    @param {number} [color] packed 0xRRGGBBAA, defaults to the current color
    @throws {Error} invalid arguments or native drawing failure */
function polygon_fill(points, color) { };
GeometryLayer.prototype.polygon_fill = polygon_fill;

/** Draw an open sampled Bézier curve from the first point to the last.
    Coordinates and clipping follow polyline. With n points, the work limit is
    (n * steps + 1) * n * n <= 1048576.
    @param {Array} points 3 to 16 dense [x, y] pairs
    @param {number} steps integer sampling parameter from 2 to 4096
    @param {number} [color] packed 0xRRGGBBAA, defaults to the current color
    @throws {Error} invalid arguments or native drawing failure */
function bezier(points, steps, color) { };
GeometryLayer.prototype.bezier = bezier;

/** Create a reusable path in layer-local pixels. Coordinates are finite
    numbers from -32768 to 32767. Its moveTo(x, y), lineTo(x, y),
    bezierCurveTo(c1x, c1y, c2x, c2y, x, y) and closePath() methods
    return the path. Begin with moveTo before adding a line or cubic.
    length() returns the measured length in pixels. pointAt(p) returns
    [x, y] by measured distance, the latest anchor for a move-only path,
    or null for an empty path. The path also works with VectorLayer.stroke().
    @returns {Object} a path with its own cached, measured geometry */
function path() { };
GeometryLayer.prototype.path = path;

/** Draw a measured prefix of a path. Stroke and pointAt clamp finite
    progress to [0, 1]. Zero progress and paths without length paint nothing.
    The offset is added before rounding to pixels and does not affect pointAt.
    @param {Object} path a path created with GeometryLayer.path() or VectorLayer.path()
    @param {Object} [options] optional end, color and offset fields
    @param {number} [options.end=1] fraction of the path's measured distance
    @param {number} [options.color] packed 0xRRGGBBAA, defaults to the current color
    @param {Array} [options.offset] two finite local coordinates, defaults to [0, 0]
    @throws {Error} invalid arguments or native drawing failure */
function stroke(path, options) { };
GeometryLayer.prototype.stroke = stroke;

/** Publish a synchronous group of marks on this canvas. The target offers
    clear(color), pixel(x,y[,color]), line(x1,y1,x2,y2[,color]),
    circle_fill(x,y,radius[,color]), polyline(points[,color]) and
    stroke(path[,options]). Colors are packed 0xRRGGBBAA; omitted colors
    use the caller's ink. Omit clear to overlay the previous drawing.
    The target records up to 65,536 raster marks and expires on callback exit.
    @param {Function} callback synchronous function receiving the drawing target
    @throws {Error} invalid drawing, async result or native publication failure */
function draw(callback) { };
GeometryLayer.prototype.draw = draw;
