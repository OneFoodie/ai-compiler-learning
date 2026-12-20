using System.ComponentModel;
using System.Drawing;
using System.Windows.Forms;
using AsmInsight.Models;
using AsmInsight.Theme;

namespace AsmInsight.Controls;

internal static class DisassemblyColumns
{
    public const int AddressX = 4;
    public const int BytesX = 132;
    public const int InstructionX = 292;

    public static int SummaryX(int width)
    {
        var remaining = Math.Max(180, width - InstructionX);
        var instWidth = Math.Max(220, (int)(remaining * 0.58));
        return Math.Min(Math.Max(InstructionX + 220, width - 120), InstructionX + instWidth);
    }

    public static int InstructionWidth(int width)
    {
        return Math.Max(80, SummaryX(width) - InstructionX - 8);
    }

    public static int SummaryWidth(int width)
    {
        return Math.Max(40, width - SummaryX(width) - 6);
    }
}

/// <summary>左侧节区 / 函数导航项（参考界面扁平风格）。</summary>
public class DebuggerRailItem : Control
{
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string ItemKey { get; set; } = string.Empty;

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Selected { get; set; }

    private bool _hover;

    public DebuggerRailItem()
    {
        SetStyle(ControlStyles.UserPaint |
                 ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer |
                 ControlStyles.ResizeRedraw, true);
        Height = 20;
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
        g.Clear(Parent?.BackColor ?? BrightTheme.Background);
        if (Selected)
        {
            using var fill = new SolidBrush(BrightTheme.Selection);
            g.FillRectangle(fill, ClientRectangle);
        }
        else if (_hover)
        {
            using var fill = new SolidBrush(BrightTheme.Hover);
            g.FillRectangle(fill, ClientRectangle);
        }

        var color = Selected ? BrightTheme.Text : BrightTheme.Text;
        TextRenderer.DrawText(g, Text, Selected ? BrightTheme.FontMonoBold : BrightTheme.FontMonoSmall,
            new Rectangle(7, 0, Math.Max(10, Width - 10), Height), color,
            TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
    }
}

/// <summary>反汇编表头：地址 / 字节 / 反汇编 / 作用说明。</summary>
public class DisassemblyHeaderControl : Control
{
    public DisassemblyHeaderControl()
    {
        SetStyle(ControlStyles.UserPaint |
                 ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer |
                 ControlStyles.ResizeRedraw, true);
        Height = 22;
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(BrightTheme.Background);
        using (var pen = new Pen(BrightTheme.SoftDivider))
        {
            g.DrawLine(pen, 0, Height - 1, Width, Height - 1);
        }

        var flags = TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis;
        TextRenderer.DrawText(g, "地址", BrightTheme.FontSmall,
            new Rectangle(DisassemblyColumns.AddressX, 0, 120, Height), BrightTheme.TextMuted, flags);
        TextRenderer.DrawText(g, "字节", BrightTheme.FontSmall,
            new Rectangle(DisassemblyColumns.BytesX, 0, 150, Height), BrightTheme.TextMuted, flags);
        TextRenderer.DrawText(g, "反汇编", BrightTheme.FontSmall,
            new Rectangle(DisassemblyColumns.InstructionX, 0,
                DisassemblyColumns.InstructionWidth(Width), Height), BrightTheme.TextMuted, flags);
        TextRenderer.DrawText(g, "作用说明", BrightTheme.FontSmall,
            new Rectangle(DisassemblyColumns.SummaryX(Width), 0,
                DisassemblyColumns.SummaryWidth(Width), Height), BrightTheme.TextMuted, flags);
    }
}

/// <summary>反汇编指令行：地址、机器码字节、语法高亮指令、中文作用说明。</summary>
public class DebuggerInstructionRow : Control
{
    private static readonly HashSet<string> Registers = new(StringComparer.OrdinalIgnoreCase)
    {
        "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp", "rip",
        "eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp", "eip",
        "ax", "bx", "cx", "dx", "al", "ah", "bl", "bh", "cl", "ch", "dl", "dh",
        "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
        "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d",
        "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7"
    };

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public InstructionItem? Item { get; set; }

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Selected { get; set; }

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string AddressText { get; set; } = string.Empty;

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string BytesText { get; set; } = string.Empty;

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string CodeText { get; set; } = string.Empty;

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string SummaryText { get; set; } = string.Empty;

    private bool _hover;

    public DebuggerInstructionRow()
    {
        SetStyle(ControlStyles.UserPaint |
                 ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer |
                 ControlStyles.ResizeRedraw, true);
        Height = 22;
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
        g.Clear(Parent?.BackColor ?? BrightTheme.Background);
        if (Selected)
        {
            using var fill = new SolidBrush(BrightTheme.Selection);
            g.FillRectangle(fill, ClientRectangle);
        }
        else if (_hover)
        {
            using var fill = new SolidBrush(BrightTheme.Hover);
            g.FillRectangle(fill, ClientRectangle);
        }

        const TextFormatFlags flags = TextFormatFlags.Left | TextFormatFlags.VerticalCenter |
                                      TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix;
        var font = BrightTheme.FontMonoSmall;

        TextRenderer.DrawText(g, AddressText, font,
            new Rectangle(DisassemblyColumns.AddressX, 0, 120, Height),
            BrightTheme.SyntaxAddress, flags);
        TextRenderer.DrawText(g, BytesText, font,
            new Rectangle(DisassemblyColumns.BytesX, 0, 152, Height),
            BrightTheme.SyntaxBytes, flags);

        DrawInstructionTokens(g, DisassemblyColumns.InstructionX, 0,
            DisassemblyColumns.InstructionWidth(Width));
        TextRenderer.DrawText(g, SummaryText, BrightTheme.FontSmall,
            new Rectangle(DisassemblyColumns.SummaryX(Width), 0,
                DisassemblyColumns.SummaryWidth(Width), Height),
            BrightTheme.SyntaxSummary, flags);
    }

    private void DrawInstructionTokens(Graphics g, int x, int y, int maxWidth)
    {
        var tokens = Tokenize(CodeText);
        var font = BrightTheme.FontMonoSmall;
        var first = true;
        var endX = x + maxWidth;
        foreach (var token in tokens)
        {
            var color = first
                ? BrightTheme.SyntaxMnemonic
                : IsRegister(token) ? BrightTheme.SyntaxRegister
                : IsImmediate(token) ? BrightTheme.SyntaxImmediate
                : BrightTheme.Text;
            var size = TextRenderer.MeasureText(g, token, font, new Size(int.MaxValue, Height),
                TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix);
            if (x + size.Width > endX) break;
            TextRenderer.DrawText(g, token, font, new Point(x, y),
                color, TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix | TextFormatFlags.Top);
            x += size.Width;
            first = false;
        }
    }

    private static IEnumerable<string> Tokenize(string code)
    {
        var text = code.Trim();
        var i = 0;
        while (i < text.Length)
        {
            var c = text[i];
            if (char.IsWhiteSpace(c))
            {
                i++;
                yield return " ";
                continue;
            }
            if (char.IsLetterOrDigit(c) || c == '_' || c == '.')
            {
                var start = i;
                while (i < text.Length &&
                       (char.IsLetterOrDigit(text[i]) || text[i] == '_' || text[i] == '.'))
                {
                    i++;
                }
                yield return text[start..i];
                continue;
            }
            yield return c.ToString();
            i++;
        }
    }

    private static bool IsRegister(string token)
    {
        return Registers.Contains(token.TrimEnd(',', '[', ']'));
    }

    private static bool IsImmediate(string token)
    {
        var t = token.Trim();
        if (t.Length == 0) return false;
        return char.IsDigit(t[0]) ||
               (t[0] == '-' && t.Length > 1 && char.IsDigit(t[1])) ||
               t.StartsWith("0x", StringComparison.OrdinalIgnoreCase);
    }
}

/// <summary>右侧寄存器行：名称 + 十六进制值，选中指令读写时高亮。</summary>
public class RegisterRow : Control
{
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string RegisterName { get; set; } = string.Empty;

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string ValueText { get; set; } = string.Empty;

    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Highlighted { get; set; }

    public RegisterRow()
    {
        SetStyle(ControlStyles.UserPaint |
                 ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer |
                 ControlStyles.ResizeRedraw, true);
        Height = 19;
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Parent?.BackColor ?? BrightTheme.Background);
        if (Highlighted)
        {
            using var fill = new SolidBrush(BrightTheme.Selection);
            g.FillRectangle(fill, ClientRectangle);
        }

        var flags = TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis;
        TextRenderer.DrawText(g, RegisterName, BrightTheme.FontMonoSmall,
            new Rectangle(6, 0, 58, Height), Color.FromArgb(0, 102, 160), flags);
        TextRenderer.DrawText(g, ValueText, BrightTheme.FontMonoSmall,
            new Rectangle(66, 0, Math.Max(40, Width - 68), Height), BrightTheme.Text, flags);
    }
}

/// <summary>右侧 RFLAGS 影响标签（扁平小方块）。</summary>
public class FlatFlagChip : Control
{
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Affected { get; set; }

    public FlatFlagChip()
    {
        SetStyle(ControlStyles.UserPaint |
                 ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer |
                 ControlStyles.ResizeRedraw, true);
        Height = 18;
        TabStop = false;
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Parent?.BackColor ?? BrightTheme.Background);
        var fillColor = Affected ? BrightTheme.Selection : BrightTheme.Surface;
        var borderColor = Affected ? BrightTheme.Accent : BrightTheme.Border;
        using (var fill = new SolidBrush(fillColor)) g.FillRectangle(fill, ClientRectangle);
        using (var pen = new Pen(borderColor)) g.DrawRectangle(pen, 0, 0, Width - 1, Height - 1);
        TextRenderer.DrawText(g, Text, BrightTheme.FontMonoSmall, ClientRectangle,
            Affected ? BrightTheme.Text : BrightTheme.TextMuted,
            TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
    }
}
