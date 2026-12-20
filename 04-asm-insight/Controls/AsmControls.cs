using System.ComponentModel;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Windows.Forms;
using AsmInsight.Models;
using AsmInsight.Theme;

namespace AsmInsight.Controls;

/// <summary>明亮主题圆角按钮，支持主按钮 / 次按钮样式。</summary>
public class ModernButton : Button
{
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Primary { get; set; }

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int CornerRadius { get; set; } = 8;

    private bool _hover;
    private bool _pressed;

    public ModernButton()
    {
        SetStyle(ControlStyles.UserPaint |
                 ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer |
                 ControlStyles.ResizeRedraw, true);
        FlatStyle = FlatStyle.Flat;
        FlatAppearance.BorderSize = 0;
        Font = BrightTheme.FontMedium;
        Cursor = Cursors.Hand;
        Height = 36;
        BackColor = BrightTheme.Surface;
    }

    protected override void OnMouseEnter(EventArgs e)
    {
        _hover = true;
        Invalidate();
        base.OnMouseEnter(e);
    }

    protected override void OnMouseLeave(EventArgs e)
    {
        _hover = false;
        _pressed = false;
        Invalidate();
        base.OnMouseLeave(e);
    }

    protected override void OnMouseDown(MouseEventArgs mevent)
    {
        _pressed = true;
        Invalidate();
        base.OnMouseDown(mevent);
    }

    protected override void OnMouseUp(MouseEventArgs mevent)
    {
        _pressed = false;
        Invalidate();
        base.OnMouseUp(mevent);
    }

    protected override void OnPaint(PaintEventArgs pevent)
    {
        var g = pevent.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.Clear(Parent?.BackColor ?? BrightTheme.Surface);

        var rect = new Rectangle(0, 0, Math.Max(1, Width - 1), Math.Max(1, Height - 1));
        using var path = BrightTheme.RoundedRect(rect, CornerRadius);

        Color fill;
        Color border;
        Color text;
        if (Primary)
        {
            fill = _pressed ? Color.FromArgb(12, 190, 104)
                 : _hover ? Color.FromArgb(32, 232, 136)
                 : BrightTheme.Brand;
            border = BrightTheme.Brand;
            text = BrightTheme.BrandOn;
        }
        else
        {
            fill = _pressed ? BrightTheme.Border
                 : _hover ? BrightTheme.SurfaceMuted
                 : BrightTheme.Surface;
            border = _hover ? BrightTheme.Brand : BrightTheme.Border;
            text = BrightTheme.Text;
        }

        if (!Enabled)
        {
            fill = BrightTheme.SurfaceMuted;
            border = BrightTheme.Border;
            text = BrightTheme.TextMuted;
        }

        using (var brush = new SolidBrush(fill)) g.FillPath(brush, path);
        using (var pen = new Pen(border, 1)) g.DrawPath(pen, path);

        const TextFormatFlags flags = TextFormatFlags.HorizontalCenter |
                                      TextFormatFlags.VerticalCenter |
                                      TextFormatFlags.EndEllipsis;
        TextRenderer.DrawText(g, Text, Font, ClientRectangle, text, flags);
    }
}

/// <summary>左侧节区 / 函数导航项。</summary>
public class RailButton : Control
{
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Badge { get; set; } = string.Empty;

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string ItemKey { get; set; } = string.Empty;

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Selected { get; set; }

    private bool _hover;

    public RailButton()
    {
        SetStyle(ControlStyles.UserPaint |
                 ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer |
                 ControlStyles.ResizeRedraw, true);
        Height = 34;
        Cursor = Cursors.Hand;
        TabStop = true;
    }

    protected override void OnMouseEnter(EventArgs e)
    {
        _hover = true;
        Invalidate();
        base.OnMouseEnter(e);
    }

    protected override void OnMouseLeave(EventArgs e)
    {
        _hover = false;
        Invalidate();
        base.OnMouseLeave(e);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.Clear(Parent?.BackColor ?? BrightTheme.Surface);

        var rect = new Rectangle(0, 0, Math.Max(1, Width - 1), Math.Max(1, Height - 1));
        using var path = BrightTheme.RoundedRect(rect, 8);

        if (Selected)
        {
            using var fill = new SolidBrush(BrightTheme.BrandSoft);
            g.FillPath(fill, path);
        }
        else if (_hover)
        {
            using var fill = new SolidBrush(BrightTheme.SurfaceMuted);
            g.FillPath(fill, path);
        }

        if (Selected)
        {
            using var pen = new Pen(BrightTheme.Brand, 1);
            g.DrawPath(pen, path);
        }

        var textColor = Selected ? BrightTheme.BrandText : BrightTheme.Text;
        var badgeColor = Selected ? BrightTheme.BrandText : BrightTheme.TextMuted;
        var textRect = new Rectangle(9, 0, Math.Max(10, Width - 12), Height);
        TextRenderer.DrawText(g, Text, BrightTheme.FontMonoBold, textRect, textColor,
            TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);

        if (!string.IsNullOrEmpty(Badge))
        {
            var badgeSize = TextRenderer.MeasureText(Badge, BrightTheme.FontSmall);
            var badgeRect = new Rectangle(Math.Max(0, Width - badgeSize.Width - 8), 0,
                badgeSize.Width + 2, Height);
            TextRenderer.DrawText(g, Badge, BrightTheme.FontSmall, badgeRect, badgeColor,
                TextFormatFlags.Right | TextFormatFlags.VerticalCenter);
        }
    }
}

/// <summary>中间指令列表中的单行指令控件。</summary>
public class InstructionRow : Control
{
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public InstructionItem? Item { get; set; }

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Selected { get; set; }

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int LineNumber { get; set; }

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string CodeText { get; set; } = string.Empty;

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string SummaryText { get; set; } = string.Empty;

    private bool _hover;

    public InstructionRow()
    {
        SetStyle(ControlStyles.UserPaint |
                 ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer |
                 ControlStyles.ResizeRedraw, true);
        Height = 48;
        Cursor = Cursors.Hand;
        TabStop = true;
    }

    protected override void OnMouseEnter(EventArgs e)
    {
        _hover = true;
        Invalidate();
        base.OnMouseEnter(e);
    }

    protected override void OnMouseLeave(EventArgs e)
    {
        _hover = false;
        Invalidate();
        base.OnMouseLeave(e);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.Clear(Parent?.BackColor ?? BrightTheme.Surface);

        var rect = new Rectangle(0, 0, Math.Max(1, Width - 1), Math.Max(1, Height - 1));
        using var path = BrightTheme.RoundedRect(rect, 8);

        if (Selected)
        {
            using var fill = new SolidBrush(BrightTheme.BrandSoft);
            g.FillPath(fill, path);
            using var pen = new Pen(BrightTheme.Brand, 1);
            g.DrawPath(pen, path);
        }
        else if (_hover)
        {
            using var fill = new SolidBrush(BrightTheme.SurfaceMuted);
            g.FillPath(fill, path);
        }

        var lineColor = Selected ? BrightTheme.BrandText : BrightTheme.TextMuted;
        var codeColor = Selected ? BrightTheme.BrandText : BrightTheme.Text;
        var summaryColor = Selected ? BrightTheme.BrandText : BrightTheme.TextMuted;

        var lineRect = new Rectangle(8, 6, 20, 18);
        TextRenderer.DrawText(g, LineNumber.ToString(), BrightTheme.FontMono, lineRect, lineColor,
            TextFormatFlags.Left | TextFormatFlags.VerticalCenter);

        var codeRect = new Rectangle(30, 4, Math.Max(20, Width - 38), 20);
        TextRenderer.DrawText(g, CodeText, BrightTheme.FontMonoBold, codeRect, codeColor,
            TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);

        var summaryRect = new Rectangle(30, 24, Math.Max(20, Width - 38), 18);
        TextRenderer.DrawText(g, SummaryText, BrightTheme.FontSmall, summaryRect, summaryColor,
            TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
    }
}

/// <summary>RFLAGS 标志位标签。</summary>
public class FlagChip : Control
{
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Affected { get; set; }

    public FlagChip()
    {
        SetStyle(ControlStyles.UserPaint |
                 ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer |
                 ControlStyles.ResizeRedraw, true);
        Height = 26;
        TabStop = false;
        Font = BrightTheme.FontSmall;
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.Clear(Parent?.BackColor ?? BrightTheme.Surface);

        var rect = new Rectangle(0, 0, Math.Max(1, Width - 1), Math.Max(1, Height - 1));
        using var path = BrightTheme.RoundedRect(rect, 8);
        var fill = Affected ? BrightTheme.BrandSoft : BrightTheme.SurfaceMuted;
        var border = Affected ? BrightTheme.Brand : BrightTheme.Border;
        var text = Affected ? BrightTheme.BrandText : BrightTheme.TextMuted;
        using (var brush = new SolidBrush(fill)) g.FillPath(brush, path);
        using (var pen = new Pen(border, 1)) g.DrawPath(pen, path);
        TextRenderer.DrawText(g, Text, BrightTheme.FontMonoBold, ClientRectangle, text,
            TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
    }
}
