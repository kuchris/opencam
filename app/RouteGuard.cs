// Keeps the two pages apart and checks their tokens. The Windows page is only served on the
// loopback port and the iPhone page only on the LAN HTTPS port; each API needs its own per-launch token.
static class RouteGuard
{
    public const string TokenHeader = "X-OpenCam-Token";

    public static IApplicationBuilder UseRouteGuard(this IApplicationBuilder app, Pairing pairing, Func<HttpContext, bool> isDesktopConnection) =>
        app.Use(async (context, next) =>
        {
            bool desktop = isDesktopConnection(context);
            string route = context.Request.Path.Value ?? "";
            if ((desktop && IsPhoneRoute(route)) || (!desktop && IsDesktopRoute(route)))
            {
                context.Response.StatusCode = StatusCodes.Status404NotFound;
                return;
            }
            if (route.StartsWith(desktop ? "/desktop/" : "/phone/", StringComparison.OrdinalIgnoreCase))
            {
                string token = context.Request.Headers[TokenHeader].ToString();
                if (token != (desktop ? pairing.DesktopToken : pairing.PhoneToken))
                {
                    context.Response.StatusCode = StatusCodes.Status403Forbidden;
                    return;
                }
            }
            context.Response.Headers.CacheControl = "no-store";
            context.Response.Headers["Content-Security-Policy"] = "default-src 'self'; img-src 'self' blob:; frame-ancestors 'none'; object-src 'none'; base-uri 'none'";
            context.Response.Headers["Referrer-Policy"] = "no-referrer";
            context.Response.Headers["Permissions-Policy"] = "camera=(self), microphone=()";
            await next();
        });

    static bool IsDesktopRoute(string route) =>
        route is "/" or "/desktop.html" or "/desktop.js" || route.StartsWith("/desktop/", StringComparison.OrdinalIgnoreCase);

    static bool IsPhoneRoute(string route) =>
        route is "/phone" or "/phone.html" or "/phone.js" || route.StartsWith("/phone/", StringComparison.OrdinalIgnoreCase);
}
