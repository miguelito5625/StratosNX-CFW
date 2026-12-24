using System.Globalization;
using System.Windows;
using System.Windows.Data;
using System.Windows.Media;
using AutoXciMerger.Models;

namespace AutoXciMerger.Converters;

public sealed class BoolToVisibilityConverter : IValueConverter
{
    public bool Invert { get; set; }

    public object Convert(object value, Type targetType, object parameter, CultureInfo culture)
    {
        bool flag = value is bool b && b;
        if (Invert) flag = !flag;
        return flag ? Visibility.Visible : Visibility.Collapsed;
    }

    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) =>
        throw new NotSupportedException();
}

public sealed class StatusToBackgroundConverter : IValueConverter
{
    private static readonly SolidColorBrush ReadyBg = Freeze(Color.FromRgb(16, 43, 38));
    private static readonly SolidColorBrush WarnBg = Freeze(Color.FromRgb(45, 34, 16));
    private static readonly SolidColorBrush ProcessingBg = Freeze(Color.FromRgb(18, 37, 58));
    private static readonly SolidColorBrush ErrorBg = Freeze(Color.FromRgb(48, 20, 25));
    private static readonly SolidColorBrush MutedBg = Freeze(Color.FromRgb(27, 35, 49));

    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) =>
        value is GameCardStatus status ? status switch
        {
            GameCardStatus.Ready or GameCardStatus.Completed => ReadyBg,
            GameCardStatus.MissingBase or GameCardStatus.Skipped or GameCardStatus.Cancelled => WarnBg,
            GameCardStatus.Processing => ProcessingBg,
            GameCardStatus.Failed => ErrorBg,
            _ => MutedBg
        } : MutedBg;

    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) =>
        throw new NotSupportedException();

    private static SolidColorBrush Freeze(Color c) { var b = new SolidColorBrush(c); b.Freeze(); return b; }
}

public sealed class StatusToBorderConverter : IValueConverter
{
    private static readonly SolidColorBrush ReadyBorder = Freeze(Color.FromRgb(26, 94, 79));
    private static readonly SolidColorBrush WarnBorder = Freeze(Color.FromRgb(112, 82, 26));
    private static readonly SolidColorBrush ProcessingBorder = Freeze(Color.FromRgb(37, 94, 150));
    private static readonly SolidColorBrush ErrorBorder = Freeze(Color.FromRgb(125, 38, 48));
    private static readonly SolidColorBrush MutedBorder = Freeze(Color.FromRgb(46, 59, 80));

    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) =>
        value is GameCardStatus status ? status switch
        {
            GameCardStatus.Ready or GameCardStatus.Completed => ReadyBorder,
            GameCardStatus.MissingBase or GameCardStatus.Skipped or GameCardStatus.Cancelled => WarnBorder,
            GameCardStatus.Processing => ProcessingBorder,
            GameCardStatus.Failed => ErrorBorder,
            _ => MutedBorder
        } : MutedBorder;

    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) =>
        throw new NotSupportedException();

    private static SolidColorBrush Freeze(Color c) { var b = new SolidColorBrush(c); b.Freeze(); return b; }
}

public sealed class StatusToForegroundConverter : IValueConverter
{
    private static readonly SolidColorBrush ReadyFg = Freeze(Color.FromRgb(45, 212, 168));
    private static readonly SolidColorBrush WarnFg = Freeze(Color.FromRgb(251, 191, 36));
    private static readonly SolidColorBrush ProcessingFg = Freeze(Color.FromRgb(56, 189, 248));
    private static readonly SolidColorBrush ErrorFg = Freeze(Color.FromRgb(248, 113, 113));
    private static readonly SolidColorBrush MutedFg = Freeze(Color.FromRgb(148, 163, 184));

    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) =>
        value is GameCardStatus status ? status switch
        {
            GameCardStatus.Ready or GameCardStatus.Completed => ReadyFg,
            GameCardStatus.MissingBase or GameCardStatus.Skipped or GameCardStatus.Cancelled => WarnFg,
            GameCardStatus.Processing => ProcessingFg,
            GameCardStatus.Failed => ErrorFg,
            _ => MutedFg
        } : MutedFg;

    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) =>
        throw new NotSupportedException();

    private static SolidColorBrush Freeze(Color c) { var b = new SolidColorBrush(c); b.Freeze(); return b; }
}

public sealed class ColorToBrushConverter : IValueConverter
{
    public object Convert(object value, Type targetType, object parameter, CultureInfo culture)
    {
        if (value is Color c)
        {
            var b = new SolidColorBrush(c);
            b.Freeze();
            return b;
        }
        return Brushes.Teal;
    }

    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) =>
        throw new NotSupportedException();
}
