#include <assert.h>
#include <stdio.h>
#include "cocoa_fullscreen.h"

static void near_value(CGFloat actual, CGFloat expected)
{
    assert(fabs(actual - expected) < 1e-7);
}

static void check_fit(CGRect game, CGRect screen, CGRect expected)
{
    CGAffineTransform forward = fullscreen_transform(game, screen);
    CGRect image = CGRectApplyAffineTransform(game, forward);
    CGRect bounds = fullscreen_bounds(game, screen, forward);

    near_value(image.origin.x, expected.origin.x);
    near_value(image.origin.y, expected.origin.y);
    near_value(image.size.width, expected.size.width);
    near_value(image.size.height, expected.size.height);
    near_value(forward.a, forward.d);
    near_value(CGRectGetMidX(bounds), game.size.width / 2);
    near_value(CGRectGetMidY(bounds), game.size.height / 2);

    /* Check the transform against the actual view layout, including a
       half-point sample (one Retina pixel) at the far edges. */
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 3; ++j)
        {
            CGFloat x = i * (game.size.width - 0.5) / 2;
            CGFloat y = j * (game.size.height - 0.5) / 2;
            CGPoint physical = CGPointMake(screen.origin.x + (x - bounds.origin.x) * screen.size.width / bounds.size.width,
                                           screen.origin.y + (y - bounds.origin.y) * screen.size.height / bounds.size.height);
            CGPoint logical = fullscreen_logical_point(physical, forward);
            near_value(logical.x, x + game.origin.x);
            near_value(logical.y, y + game.origin.y);
            assert(CGRectContainsPoint(image, physical));
        }
    }

    CGRect clip = fullscreen_clip_rect(game, forward);
    near_value(clip.origin.x, image.origin.x);
    near_value(clip.origin.y, image.origin.y);
    near_value(clip.size.width, image.size.width);
    near_value(clip.size.height, image.size.height);
}

/* Wine converts to pixels and floors both axes. An approximate match can
   still land in the adjacent pixel, especially on a display to the left. */
static void check_pixels(CGRect game, CGRect screen, int pixels_per_point)
{
    CGAffineTransform forward = fullscreen_transform(game, screen);
    int width = game.size.width * pixels_per_point;
    int height = game.size.height * pixels_per_point;

    for (int i = 0; i < width || i < height; ++i)
    {
        CGPoint pixel = CGPointMake(game.origin.x * pixels_per_point + i % width,
                                    game.origin.y * pixels_per_point + i % height);
        CGPoint point = CGPointMake(pixel.x / pixels_per_point, pixel.y / pixels_per_point);
        CGPoint physical = CGPointApplyAffineTransform(point, forward);
        CGPoint logical = fullscreen_logical_point(physical, forward);
        assert(floor(logical.x * pixels_per_point) == pixel.x);
        assert(floor(logical.y * pixels_per_point) == pixel.y);

        /* Preserve real fractions just below an integer boundary. */
        point.x -= 0.001;
        point.y -= 0.001;
        physical = CGPointApplyAffineTransform(point, forward);
        logical = fullscreen_logical_point(physical, forward);
        near_value(logical.x, point.x);
        near_value(logical.y, point.y);
    }
}

int main(void)
{
    CGRect game = CGRectMake(111, 75, 1024, 768);
    CGRect screen = CGRectMake(0, 0, 1920, 1080);
    check_fit(game, screen, CGRectMake(240, 0, 1440, 1080));
    assert(!CGRectContainsPoint(CGRectApplyAffineTransform(game, fullscreen_transform(game, screen)),
                                CGPointMake(239, 540)));

    /* Nonzero display origins, letterboxing, fractional Retina coordinates,
       a smaller display, and a window that needs no scaling. */
    check_fit(CGRectMake(-1700.5, 90, 1280, 720), CGRectMake(-1728, 38, 1728, 1117),
              CGRectMake(-1728, 110.5, 1728, 972));
    check_fit(CGRectMake(99, -800, 2560, 1440), CGRectMake(0, -900, 1440, 900),
              CGRectMake(0, -855, 1440, 810));
    check_fit(game, game, game);
    check_pixels(CGRectMake(577, 330, 800, 600), CGRectMake(0, 0, 1512, 945), 1);
    check_pixels(CGRectMake(-1700.5, 90, 1280, 720), CGRectMake(-1728, 38, 1728, 1117), 2);
    check_pixels(CGRectMake(99, -800, 2560, 1440), CGRectMake(0, -900, 1440, 900), 1);
    assert(CGAffineTransformIsIdentity(fullscreen_transform(CGRectZero, screen)));
    assert(CGAffineTransformIsIdentity(fullscreen_transform(game, CGRectZero)));

    CGRect pixel = CGRectMake(10, 20, 0.5, 0.5);
    assert(CGRectEqualToRect(fullscreen_clip_rect(pixel, CGAffineTransformIdentity), pixel));
    assert(CGRectEqualToRect(fullscreen_clip_rect(pixel, CGAffineTransformMakeScale(0.5, 0.5)),
                             CGRectMake(5, 10, 1, 1)));
    puts("Fullscreen scaling, pointer mapping and cursor clipping passed.");
    return 0;
}
