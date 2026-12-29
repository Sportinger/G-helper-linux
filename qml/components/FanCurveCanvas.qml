import QtQuick
import "../theme"

// Editable fan curve: temperature on x, fan speed on y
Canvas {
    id: canvas

    property var curveData: []
    property color curveColor: Theme.accent
    property bool curveActive: true
    property int dragIndex: -1
    property string label: ""
    property int liveTemp: 0      // current temperature, drawn as a marker
    onLiveTempChanged: requestPaint()
    property string liveNote: ""   // shown instead if there is no temperature
    onLiveNoteChanged: requestPaint()

    // Local copy that is edited while dragging
    property var internalCurve: []

    // Temperature axis: at least 50..100 °C, extended downwards if the
    // hardware curve starts lower (firmware curves often start at 30 °C)
    readonly property int padding: 35
    property int minTemp: 50
    readonly property int maxTemp: 100

    signal curveChanged(var newCurve)

    // Always follow the data from asusd, except while the user drags
    onCurveDataChanged: {
        if (dragIndex < 0)
            initFromExternal()
    }
    onCurveActiveChanged: requestPaint()
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()

    Component.onCompleted: initFromExternal()

    function initFromExternal() {
        var curve = []
        var lowest = 50
        if (curveData) {
            for (var i = 0; i < curveData.length; i++) {
                curve.push({ temp: curveData[i].temp, fan: curveData[i].fan })
                lowest = Math.min(lowest, curveData[i].temp)
            }
        }
        minTemp = Math.max(0, Math.floor(lowest / 10) * 10)
        internalCurve = curve
        requestPaint()
    }

    function tempToX(temp) {
        // Firmware curves may use e.g. 255 °C for "never reached" points;
        // draw those at the right edge
        var t = Math.min(temp, maxTemp)
        return padding + (t - minTemp) / (maxTemp - minTemp) * (width - padding * 2)
    }

    function fanToY(fan) {
        return height - padding - (fan / 100) * (height - padding * 2)
    }

    MouseArea {
        id: dragArea
        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true

        onPressed: function(mouse) {
            canvas.dragIndex = canvas.findNearestPoint(mouse.x, mouse.y)
            canvas.requestPaint()
        }

        onPositionChanged: function(mouse) {
            var i = canvas.dragIndex
            var curve = canvas.internalCurve
            if (!pressed || i < 0 || curve.length === 0)
                return

            var coords = canvas.screenToData(mouse.x, mouse.y)

            // asusd rejects curves where temperature or fan speed goes
            // down, so keep each point between its neighbours
            var minT = i > 0 ? curve[i - 1].temp : canvas.minTemp
            var maxT = i < curve.length - 1 ? Math.min(curve[i + 1].temp, canvas.maxTemp) : canvas.maxTemp
            var minF = i > 0 ? curve[i - 1].fan : 0
            var maxF = i < curve.length - 1 ? curve[i + 1].fan : 100

            curve[i].temp = Math.max(minT, Math.min(maxT, coords.temp))
            curve[i].fan = Math.max(minF, Math.min(maxF, coords.fan))
            canvas.requestPaint()
        }

        onReleased: function(mouse) {
            if (canvas.dragIndex >= 0 && canvas.internalCurve.length > 0) {
                var curveCopy = []
                for (var i = 0; i < canvas.internalCurve.length; i++) {
                    curveCopy.push({
                        temp: canvas.internalCurve[i].temp,
                        fan: canvas.internalCurve[i].fan
                    })
                }
                canvas.dragIndex = -1
                canvas.curveChanged(curveCopy)
            }
            canvas.dragIndex = -1
            canvas.requestPaint()
        }
    }

    function findNearestPoint(mx, my) {
        if (!internalCurve || internalCurve.length === 0) return -1

        var best = -1
        var bestDist = 18
        for (var i = 0; i < internalCurve.length; i++) {
            var x = tempToX(internalCurve[i].temp)
            var y = fanToY(internalCurve[i].fan)
            var dist = Math.sqrt(Math.pow(mx - x, 2) + Math.pow(my - y, 2))
            if (dist < bestDist) {
                best = i
                bestDist = dist
            }
        }
        return best
    }

    function screenToData(mx, my) {
        var w = width - padding * 2
        var h = height - padding * 2

        var temp = Math.round(minTemp + (mx - padding) / w * (maxTemp - minTemp))
        var fan = Math.round(100 - (my - padding) / h * 100)

        temp = Math.max(minTemp, Math.min(maxTemp, temp))
        fan = Math.max(0, Math.min(100, fan))

        return { temp: temp, fan: fan }
    }

    onPaint: {
        var ctx = getContext("2d")
        ctx.reset()

        var w = width - padding * 2
        var h = height - padding * 2

        // Background
        ctx.fillStyle = Theme.background
        ctx.fillRect(padding, padding, w, h)

        // Grid
        ctx.strokeStyle = Theme.border
        ctx.lineWidth = 0.5

        // Horizontal grid lines (fan %)
        for (var i = 0; i <= 5; i++) {
            var y = padding + h * i / 5
            ctx.beginPath()
            ctx.moveTo(padding, y)
            ctx.lineTo(padding + w, y)
            ctx.stroke()

            ctx.fillStyle = Theme.textSecondary
            ctx.font = "9px sans-serif"
            ctx.textAlign = "right"
            ctx.fillText((100 - i * 20) + "%", padding - 4, y + 3)
        }

        // Vertical grid lines (temperature, every 10 °C)
        var steps = (maxTemp - minTemp) / 10
        for (var j = 0; j <= steps; j++) {
            var x = padding + w * j / steps
            ctx.beginPath()
            ctx.moveTo(x, padding)
            ctx.lineTo(x, padding + h)
            ctx.stroke()

            ctx.fillStyle = Theme.textSecondary
            ctx.textAlign = "center"
            ctx.fillText((minTemp + j * 10) + "°", x, height - padding + 12)
        }

        if (liveTemp <= 0 && liveNote !== "") {
            ctx.fillStyle = Theme.textSecondary
            ctx.textAlign = "right"
            ctx.fillText(liveNote, padding + w, padding - 6)
        }

        // Where the laptop is right now
        if (liveTemp > 0) {
            var liveX = tempToX(Math.max(minTemp, liveTemp))
            ctx.strokeStyle = Theme.textSecondary
            ctx.lineWidth = 1
            ctx.setLineDash([4, 4])
            ctx.beginPath()
            ctx.moveTo(liveX, padding)
            ctx.lineTo(liveX, padding + h)
            ctx.stroke()
            ctx.setLineDash([])
            ctx.fillStyle = Theme.textPrimary
            ctx.textAlign = "center"
            ctx.fillText(qsTr("now %1°").arg(liveTemp), liveX, padding - 6)
        }

        if (!internalCurve || internalCurve.length === 0) return
        var drawCurve = internalCurve

        // Draw curve (dimmed when the firmware curve is in control)
        ctx.globalAlpha = curveActive ? 1.0 : 0.45
        ctx.strokeStyle = curveColor
        ctx.lineWidth = 2
        ctx.beginPath()
        for (var k = 0; k < drawCurve.length; k++) {
            var px = tempToX(drawCurve[k].temp)
            var py = fanToY(drawCurve[k].fan)
            if (k === 0)
                ctx.moveTo(px, py)
            else
                ctx.lineTo(px, py)
        }
        ctx.stroke()

        // Soft fill below the curve
        ctx.lineTo(tempToX(drawCurve[drawCurve.length - 1].temp), padding + h)
        ctx.lineTo(tempToX(drawCurve[0].temp), padding + h)
        ctx.closePath()
        ctx.globalAlpha = curveActive ? 0.12 : 0.05
        ctx.fillStyle = curveColor
        ctx.fill()
        ctx.globalAlpha = curveActive ? 1.0 : 0.45

        // Draw points
        for (var m = 0; m < drawCurve.length; m++) {
            var ptx = tempToX(drawCurve[m].temp)
            var pty = fanToY(drawCurve[m].fan)

            ctx.beginPath()
            ctx.arc(ptx, pty, dragIndex === m ? 7 : 5, 0, Math.PI * 2)
            ctx.fillStyle = dragIndex === m ? Theme.accentLight : curveColor
            ctx.fill()
            ctx.strokeStyle = Theme.textPrimary
            ctx.lineWidth = 1.5
            ctx.stroke()

            if (dragIndex === m) {
                ctx.fillStyle = Theme.textPrimary
                ctx.textAlign = "center"
                ctx.fillText(drawCurve[m].temp + "° / " + Math.round(drawCurve[m].fan) + "%", ptx, pty - 12)
            }
        }
        ctx.globalAlpha = 1.0
    }
}
