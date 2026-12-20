using System.Drawing;
using System.Drawing.Drawing2D;

namespace AsmInsight.Theme;

/// <summary>参考界面的暖色浅色调试器主题：奶油底色 + 扁平分栏 + 经典语法高亮色。</summary>
internal static class BrightTheme
{
    // 参考界面采样得到的主色：背景 #FFF8F0，分隔区 #F0F0F0 / #C0C0C0
    public static readonly Color Background = Color.FromArgb(255, 248, 240);
    public static readonly Color Surface = Color.FromArgb(255, 248, 240);
    public static readonly Color SurfaceMuted = Color.FromArgb(240, 240, 240);
    public static readonly Color Text = Color.Black;
    public static readonly Color TextMuted = Color.FromArgb(130, 135, 144);
    public static readonly Color Border = Color.FromArgb(192, 192, 192);
    public static readonly Color SoftDivider = Color.FromArgb(240, 240, 240);

    // 参考图中的高亮与语法色
    public static readonly Color Selection = Color.FromArgb(255, 248, 206);       // #FFF8CE
    public static readonly Color Hover = Color.FromArgb(255, 248, 222);           // #FFF8DE
    public static readonly Color Accent = Color.FromArgb(255, 181, 96);           // #FFB160
    public static readonly Color AccentSoft = Color.FromArgb(218, 240, 248);      // 浅青蓝
    public static readonly Color SyntaxAddress = Color.FromArgb(130, 135, 144);   // #828790
    public static readonly Color SyntaxBytes = Color.FromArgb(144, 56, 0);        // #903800
    public static readonly Color SyntaxMnemonic = Color.FromArgb(58, 0, 96);      // #3A0060
    public static readonly Color SyntaxRegister = Color.FromArgb(144, 56, 54);    // #903836
    public static readonly Color SyntaxImmediate = Color.FromArgb(180, 90, 20);
    public static readonly Color SyntaxComment = Color.FromArgb(96, 110, 130);
    public static readonly Color SyntaxSummary = Color.FromArgb(144, 56, 54);

    // 兼容旧控件（若后续复用）
    public static readonly Color Brand = Color.FromArgb(102, 177, 240);
    public static readonly Color BrandSoft = Color.FromArgb(255, 248, 206);
    public static readonly Color BrandText = Color.FromArgb(58, 0, 96);
    public static readonly Color BrandOn = Color.White;

    public static readonly Font FontBody = new("Segoe UI", 9f, FontStyle.Regular);
    public static readonly Font FontMedium = new("Segoe UI", 9f, FontStyle.Bold);
    public static readonly Font FontSmall = new("Segoe UI", 8f, FontStyle.Regular);
    public static readonly Font FontTitle = new("Segoe UI", 11f, FontStyle.Bold);
    public static readonly Font FontAppTitle = new("Segoe UI", 13f, FontStyle.Bold);
    public static readonly Font FontMono = new("Consolas", 9.5f, FontStyle.Regular);
    public static readonly Font FontMonoSmall = new("Consolas", 8.5f, FontStyle.Regular);
    public static readonly Font FontMonoBold = new("Consolas", 9.5f, FontStyle.Bold);
    public static readonly Font FontMonoTitle = new("Consolas", 12f, FontStyle.Bold);

    public static GraphicsPath RoundedRect(Rectangle rect, int radius)
    {
        var path = new GraphicsPath();
        if (radius <= 0)
        {
            path.AddRectangle(rect);
            return path;
        }

        var d = Math.Min(radius * 2, Math.Min(rect.Width, rect.Height));
        path.AddArc(rect.X, rect.Y, d, d, 180, 90);
        path.AddArc(rect.Right - d, rect.Y, d, d, 270, 90);
        path.AddArc(rect.Right - d, rect.Bottom - d, d, d, 0, 90);
        path.AddArc(rect.X, rect.Bottom - d, d, d, 90, 90);
        path.CloseFigure();
        return path;
    }
}
