#include "icon.h"

namespace atrium {

namespace {

winrt::com_ptr<ID2D1PathGeometry> Build(ID2D1Factory* factory, const IconShape& shape)
{
    winrt::com_ptr<ID2D1PathGeometry> path;
    winrt::com_ptr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(path.put())) || FAILED(path->Open(sink.put())))
        return {};
    const D2D1_FIGURE_BEGIN begin = shape.filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW;
    const float* p = shape.ops.data();
    const float* end = p + shape.ops.size();
    bool open = false;
    while (p < end) {
        switch (int(*p++)) {
        case 0:
            if (open)
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->BeginFigure(D2D1::Point2F(p[0], p[1]), begin);
            open = true;
            p += 2;
            break;
        case 1:
            sink->AddLine(D2D1::Point2F(p[0], p[1]));
            p += 2;
            break;
        case 2:
            sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(p[0], p[1]), D2D1::Point2F(p[2], p[3]), D2D1::Point2F(p[4], p[5])));
            p += 6;
            break;
        default: sink->EndFigure(D2D1_FIGURE_END_CLOSED); open = false;
        }
    }
    if (open)
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close()))
        return {};
    return path;
}

} // namespace

void DrawIcon(ID2D1DeviceContext* d2d, ID2D1SolidColorBrush* brush, IconCache* cache, Icon icon, float cx, float cy, IconSize size, D2D1_COLOR_F ink)
{
    winrt::com_ptr<ID2D1Factory> factory;
    d2d->GetFactory(factory.put());
    if (cache->factory.get() != factory.get()) {
        cache->Clear();
        cache->factory = factory;
    }
    const IconShape& shape = kIconShapes[size_t(icon)];
    auto& path = cache->paths[size_t(icon)];
    if (!path)
        path = Build(factory.get(), shape);
    if (!path)
        return;
    const float k = IconScale(size);
    D2D1_MATRIX_3X2_F previous;
    d2d->GetTransform(&previous);
    d2d->SetTransform(D2D1::Matrix3x2F::Translation(-kIconGridMid, -kIconGridMid) * D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation(cx, cy) *
                      previous);
    brush->SetColor(ink);
    if (shape.filled)
        d2d->FillGeometry(path.get(), brush);
    else
        d2d->DrawGeometry(path.get(), brush, size.stroke / k, RoundStroke(d2d, &cache->stroke));
    d2d->SetTransform(previous);
}

} // namespace atrium
